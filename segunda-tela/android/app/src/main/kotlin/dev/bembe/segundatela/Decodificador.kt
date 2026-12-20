package dev.bembe.segundatela

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.util.Log
import android.view.Surface
import dev.bembe.segundatela.protocolo.AnnexB
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Protocolo
import java.io.Closeable
import java.nio.ByteBuffer
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

internal const val TAG = "segundatela"

/** Os codecs que este aparelho decodifica, para o OLA: H.264 sempre; H.265 só com decodificador de hardware. */
internal fun codecsDoAparelho(): Int {
    val hevc = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.any {
        !it.isEncoder && it.isHardwareAccelerated && MediaFormat.MIMETYPE_VIDEO_HEVC in it.supportedTypes
    }
    return Protocolo.bitCodec(Protocolo.CODEC_H264) or (if (hevc) Protocolo.bitCodec(Protocolo.CODEC_H265) else 0)
}

/**
 * Decodifica o H.264 da segunda tela numa Surface, em baixa latência: cada VIDEO é um buffer de entrada com a hora
 * de chegada como pts, e cada saída vai para a tela assim que sai do decodificador, marcada com a hora de agora (o
 * instante do protocolo é do relógio do PS5 e não serve de horário de exibição aqui; ele só entra no [medidor]).
 *
 * Roda numa thread própria. Enquanto não há Surface (a view ainda está nascendo) guarda os quadros desde o último
 * IDR, para o primeiro quadro-chave não se perder. Quadros não-chave antes do primeiro IDR, ou depois de um
 * descarte, são jogados fora até o próximo IDR, que o [aoPerderSequencia] pede ao PS5 (PEDIR_CHAVE) a cada quadro
 * jogado fora, até a chave chegar (a sessão limita os pedidos): no modo de baixa latência da Venc não há quadro-chave
 * periódico, e um pedido perdido não pode deixar a imagem parada.
 *
 * Com a imagem já na tela, o atraso tem teto: passando de [LIMITE_ATRASO] quadros esperando, os quadros novos são
 * jogados fora até o próximo IDR, sem nunca bloquear a thread da rede.
 *
 * Se o decodificador não sobe, as tentativas seguintes vão perdendo ajustes: sem as chaves de baixa latência e de
 * prioridade, depois o próximo decodificador do aparelho (até o de software). Passando de [MAX_FALHAS] seguidas sem
 * imagem, [aoDesistir] encerra a sessão com um texto (em vez de "Aguardando o primeiro quadro…" para sempre).
 */
class Decodificador(
    private val aoPrimeiroQuadro: () -> Unit,
    private val aoDesistir: (String) -> Unit = {},
) : Closeable {
    /** Um VIDEO com a hora em que chegou inteiro (µs no relógio do aparelho), que também vira o pts no codec. */
    private class Quadro(val video: Mensagem.Video, val chegadaUs: Long)

    /** A sequência quebrou e só um quadro-chave a retoma (thread da rede ou do decodificador; a [Sessao] liga). */
    @Volatile var aoPerderSequencia: (() -> Unit)? = null

    private val fila = LinkedBlockingQueue<Quadro>()
    /** Só a thread da rede mexe: pts estritamente crescente. */
    private var ultimoPts = 0L
    /** Só a thread da rede mexe: depois de um descarte por atraso, espera o próximo IDR. */
    private var descartandoAteChave = false
    /** Quadros já tirados da [fila] e ainda não entregues ao codec (só conta com o codec ativo). */
    @Volatile private var pendentesNoCodec = 0
    private val perdeuSequencia = AtomicBoolean()
    private val primeiro = AtomicBoolean(true)
    @Volatile private var rodando = true
    @Volatile private var surface: Surface? = null
    @Volatile private var surfaceEmUso: Surface? = null
    @Volatile private var largura = 0
    @Volatile private var codecVideo = Protocolo.CODEC_H264
    @Volatile private var altura = 0

    /** Quadros que foram para a tela. */
    val renderizados = AtomicInteger()
    /** Quadros jogados fora (fila cheia, esperando IDR, erro do decodificador). */
    val descartados = AtomicInteger()
    @Volatile var nomeDecodificador: String? = null
        private set
    /** Atraso por trecho; a Sessao alimenta o relógio pelo PING e lê o resumo. */
    val medidor = MedidorAtraso()

    /** O onFrameRenderedListener precisa de um Looper; a thread do vídeo não tem. */
    private val threadTela = HandlerThread("ST-Tela").apply { start() }
    private val handlerTela = Handler(threadTela.looper)
    private val aoExibir = MediaCodec.OnFrameRenderedListener { _, pts, nanos -> medidor.naTela(pts, nanos / 1000) }

    /** O decodificador da sessão anterior, que pode ainda estar soltando o codec (o close agora é fora da thread principal). */
    private val anterior: Thread? = ultimoTrabalho

    private val trabalho = thread(name = "ST-Video") {
        Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY)
        try {
            // dois codecs de hardware ao mesmo tempo podem não caber: o novo só abre depois de o anterior fechar
            anterior?.join(1500)
            laco()
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
        } catch (e: Exception) {
            Log.w(TAG, "Decodificador parou: $e")
        }
    }

    fun configurar(largura: Int, altura: Int, codec: Int = Protocolo.CODEC_H264) {
        codecVideo = codec
        this.largura = largura
        this.altura = altura
    }

    /**
     * Troca a Surface (null = a view sumiu). Ao tirar a Surface, espera um pouco o decodificador soltá-la, porque
     * depois do surfaceDestroyed ela deixa de valer.
     */
    fun definirSurface(nova: Surface?) {
        surface = nova
        if (nova == null) {
            val limite = System.nanoTime() + 500_000_000L
            while (surfaceEmUso != null && trabalho.isAlive && System.nanoTime() < limite) Thread.sleep(2)
        }
    }

    /**
     * Chamado na thread da rede, com a hora em que o VIDEO acabou de chegar. Nunca bloqueia: com o decodificador
     * atrasado, descarta até o próximo IDR.
     */
    fun entregar(video: Mensagem.Video, chegadaUs: Long) {
        if (!rodando) return
        val pts = if (chegadaUs > ultimoPts) chegadaUs else ultimoPts + 1
        ultimoPts = pts
        medidor.chegou(pts, video.instanteUs)
        val quadro = Quadro(video, pts)
        if (video.chave) {
            // o IDR recomeça a imagem: o que ainda está na fila ficou velho
            descartandoAteChave = false
            var velhos = 0
            while (fila.poll() != null) velhos++
            if (velhos > 0) descartados.addAndGet(velhos)
            fila.offer(quadro)
            return
        }
        if (descartandoAteChave) {
            descartados.incrementAndGet()
            aoPerderSequencia?.invoke() // a chave ainda não veio: pede de novo
            return
        }
        val atraso = fila.size + pendentesNoCodec
        // antes da primeira imagem a fila folga (a Surface e o codec ainda estão nascendo); o laço guarda até 90
        val limite = if (renderizados.get() > 0) LIMITE_ATRASO else LIMITE_PARTIDA
        if (atraso >= limite) {
            // os quadros já na fila seguem uma sequência sem buraco e ainda decodificam; daqui até o IDR, não
            descartandoAteChave = true
            descartados.incrementAndGet()
            aoPerderSequencia?.invoke()
            return
        }
        fila.offer(quadro)
    }

    private fun laco() {
        var codec: MediaCodec? = null
        val pendentes = ArrayDeque<Quadro>()
        var esperandoChave = true
        var falhas = 0
        var emVoo = 0 // entregues ao codec e ainda não saíram
        val info = MediaCodec.BufferInfo()

        fun descartarTudo() {
            descartados.addAndGet(pendentes.size)
            pendentes.clear()
            esperandoChave = true
            aoPerderSequencia?.invoke()
        }

        fun soltar() {
            codec?.let {
                try { it.stop() } catch (_: Exception) {}
                try { it.release() } catch (e: Exception) { Log.w(TAG, "release do decodificador: $e") }
            }
            codec = null
            surfaceEmUso = null
            emVoo = 0
            pendentesNoCodec = 0
        }

        try {
            while (rodando) {
                val s = surface
                if (codec != null && (s == null || s !== surfaceEmUso || !s.isValid)) {
                    soltar()
                    descartarTudo()
                }
                if (perdeuSequencia.getAndSet(false)) descartarTudo()

                // com quadro dentro do codec não fica parado na fila: a saída é drenada logo abaixo
                val v = if (codec != null && (emVoo > 0 || pendentes.isNotEmpty())) fila.poll()
                else fila.poll(4, TimeUnit.MILLISECONDS)
                if (v != null) {
                    if (v.video.chave) {
                        descartados.addAndGet(pendentes.size)
                        pendentes.clear()
                        esperandoChave = false
                        // o IDR põe a conta em dia: um quadro que o codec engoliu sem devolver não prende o laço
                        emVoo = 0
                    }
                    if (esperandoChave) {
                        descartados.incrementAndGet()
                        aoPerderSequencia?.invoke() // a chave ainda não veio: pede de novo
                    } else pendentes.addLast(v)
                    // decodificador sem Surface ou muito atrasado: melhor esperar o próximo IDR
                    if (pendentes.size > 90) descartarTudo()
                }

                if (codec == null && pendentes.isNotEmpty() && s != null && s.isValid && largura > 0) {
                    // marca a Surface como em uso ANTES de criar e confere se ela ainda vale: o definirSurface(null)
                    // escreve surface e lê surfaceEmUso, aqui é o contrário, então um dos dois vê o outro
                    surfaceEmUso = s
                    if (surface !== s) {
                        surfaceEmUso = null
                        continue
                    }
                    try {
                        codec = criar(s, pendentes.first().video, falhas)
                        // a contagem só zera com imagem na tela (abaixo): um codec que sobe e não decodifica também falha
                    } catch (e: Exception) {
                        Log.w(TAG, "Não deu para criar o decodificador (tentativa ${falhas + 1}): $e")
                        soltar()
                        descartarTudo()
                        if (++falhas >= MAX_FALHAS) {
                            aoDesistir("O celular não conseguiu abrir o decodificador de vídeo")
                            return
                        }
                        if (falhas >= 3) Thread.sleep(500)
                    }
                }

                val ativo = codec
                if (ativo == null) {
                    pendentesNoCodec = 0
                    continue
                }
                try {
                    while (pendentes.isNotEmpty()) {
                        val r = submeter(ativo, pendentes.first())
                        if (r == SEM_BUFFER) break
                        pendentes.removeFirst()
                        // buffer vazio (quadro grande demais) não gera saída: não conta
                        if (r == SUBMETIDO) emVoo++
                    }
                    pendentesNoCodec = pendentes.size
                    // nada novo chegando: espera até 1 ms pela saída em vez de girar
                    emVoo -= drenar(ativo, info, if (v == null && emVoo > 0) 1000L else 0L)
                    if (emVoo < 0) emVoo = 0
                    if (renderizados.get() > 0) falhas = 0
                } catch (e: Exception) {
                    // CodecException e IllegalStateException (Surface que morreu no meio)
                    Log.w(TAG, "Erro no decodificador: $e")
                    soltar()
                    descartarTudo()
                    // antes da primeira imagem, erro no codec conta como falha dele (a próxima tentativa troca os ajustes)
                    if (renderizados.get() == 0 && ++falhas >= MAX_FALHAS) {
                        aoDesistir("O decodificador de vídeo do celular falhou")
                        return
                    }
                }
            }
        } finally {
            soltar()
        }
    }

    /**
     * [tentativa] 0: todos os ajustes de baixa latência no primeiro decodificador de hardware; 1: o mesmo, sem eles;
     * 2 em diante: o decodificador seguinte da lista (hardware primeiro, o de software por último), sem eles.
     */
    private fun criar(s: Surface, chave: Mensagem.Video, tentativa: Int): MediaCodec {
        val hevc = codecVideo == Protocolo.CODEC_H265
        val mime = if (hevc) MediaFormat.MIMETYPE_VIDEO_HEVC else MediaFormat.MIMETYPE_VIDEO_AVC
        val formato = MediaFormat.createVideoFormat(mime, largura, altura)
        val completo = tentativa == 0
        // os mesmos ajustes do nremoteplay: prioridade de tempo real, buffer folgado, BT.709 em faixa limitada
        // (o st_cor.c converte em BT.709 limitado e o SPS da Venc diz o mesmo)
        if (completo) formato.setInteger(MediaFormat.KEY_PRIORITY, 0)
        formato.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, maxOf(2 * 1024 * 1024, chave.tamanho * 2))
        formato.setInteger(MediaFormat.KEY_COLOR_RANGE, MediaFormat.COLOR_RANGE_LIMITED)
        formato.setInteger(MediaFormat.KEY_COLOR_STANDARD, MediaFormat.COLOR_STANDARD_BT709)
        formato.setInteger(MediaFormat.KEY_COLOR_TRANSFER, MediaFormat.COLOR_TRANSFER_SDR_VIDEO)
        val candidatos = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos.filter {
            !it.isEncoder && mime in it.supportedTypes && it.getCapabilitiesForType(mime).isFormatSupported(formato)
        }.sortedBy { if (it.isHardwareAccelerated) 0 else 1 }
        val escolhido = candidatos.getOrNull(if (tentativa < 2) 0 else minOf(tentativa - 1, candidatos.size - 1))
        val baixaLatencia = completo && escolhido?.getCapabilitiesForType(mime)
            ?.isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency) == true
        if (baixaLatencia) formato.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
        // Sem isto o decodificador da Qualcomm (c2.qti.avc.decoder, o do S25) segura cada quadro até a próxima entrada:
        // medido em 19/12/2026, 36 ms de "dec" a 30 fps, um quadro inteiro (com elas, 4 ms). As chaves do fabricante:
        // saída sem esperar, na ordem de decodificação. Em decodificador de outro fabricante, chave desconhecida é
        // ignorada (o Codec2 só traduz o que o componente declara; o OMX ignora o que não conhece).
        // PREMISSA do picture-order: o stream não reordena quadros. Vale para a Venc do PS5 como a segunda tela a
        // configura (H.264 Main, só P, SPS com max_num_reorder_frames 0 e max_dec_frame_buffering 1, conferido no
        // ffmpeg trace_headers em 19/12/2026). Se um dia o PS5 mandar quadros B, tirar esta chave: a imagem sairia
        // fora de ordem sem erro nenhum.
        if (completo) {
            formato.setInteger("vendor.qti-ext-dec-low-latency.enable", 1)
            formato.setInteger("vendor.qti-ext-dec-picture-order.enable", 1)
            formato.setInteger("vendor.rtc-ext-dec-low-latency.enable", 1) // Exynos
        }
        // os parâmetros vêm na frente do IDR; também vão para o csd para o configure já saber o formato
        // (H.264: SPS no csd-0 e PPS no csd-1; H.265: VPS, SPS e PPS juntos no csd-0)
        if (hevc) {
            AnnexB.parametrosHevc(chave.buffer, chave.inicio, chave.inicio + chave.tamanho)?.let {
                formato.setByteBuffer("csd-0", ByteBuffer.wrap(it))
            }
        } else {
            AnnexB.parametros(chave.buffer, chave.inicio, chave.inicio + chave.tamanho)?.let { (sps, pps) ->
                formato.setByteBuffer("csd-0", ByteBuffer.wrap(sps))
                formato.setByteBuffer("csd-1", ByteBuffer.wrap(pps))
            }
        }
        val codec = if (escolhido != null) MediaCodec.createByCodecName(escolhido.name)
        else MediaCodec.createDecoderByType(mime)
        try {
            codec.configure(formato, s, null, 0)
            codec.setOnFrameRenderedListener(aoExibir, handlerTela)
            codec.start()
        } catch (e: Exception) {
            try { codec.release() } catch (_: Exception) {}
            throw e
        }
        nomeDecodificador = codec.name
        Log.i(TAG, "Decodificador ${codec.name} ${if (hevc) "H.265" else "H.264"} ${largura}x$altura tentativa $tentativa " +
            "baixa latência=$baixaLatencia ajustes do fabricante=$completo")
        return codec
    }

    /** Devolve [SUBMETIDO], [VAZIO] (o buffer voltou vazio) ou [SEM_BUFFER] (o codec não tem buffer livre). */
    private fun submeter(codec: MediaCodec, q: Quadro): Int {
        val v = q.video
        val indice = codec.dequeueInputBuffer(2000)
        if (indice < 0) return SEM_BUFFER
        val destino = codec.getInputBuffer(indice) ?: throw IllegalStateException("buffer de entrada nulo")
        destino.clear()
        if (destino.remaining() < v.tamanho) {
            // quadro maior que o buffer: devolve vazio e espera o próximo IDR
            codec.queueInputBuffer(indice, 0, 0, q.chegadaUs, 0)
            perdeuSequencia.set(true)
            return VAZIO
        }
        destino.put(v.buffer, v.inicio, v.tamanho)
        codec.queueInputBuffer(indice, 0, v.tamanho, q.chegadaUs, 0)
        return SUBMETIDO
    }

    /** Manda para a tela tudo o que saiu do codec; devolve quantos buffers saíram. */
    private fun drenar(codec: MediaCodec, info: MediaCodec.BufferInfo, primeiraEsperaUs: Long): Int {
        var saiu = 0
        var esperaUs = primeiraEsperaUs
        while (true) {
            val indice = codec.dequeueOutputBuffer(info, esperaUs)
            esperaUs = 0
            when {
                indice >= 0 -> {
                    saiu++
                    val mostrar = info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM == 0
                    // horário de exibição = agora: nada espera, e entre dois quadros no mesmo vsync o mais novo ganha
                    if (mostrar) codec.releaseOutputBuffer(indice, System.nanoTime())
                    else codec.releaseOutputBuffer(indice, false)
                    if (mostrar) {
                        medidor.decodificado(info.presentationTimeUs, agoraUs())
                        renderizados.incrementAndGet()
                        if (primeiro.getAndSet(false)) aoPrimeiroQuadro()
                    }
                }
                indice == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> continue
                else -> return saiu
            }
        }
    }

    init {
        ultimoTrabalho = trabalho
    }

    private companion object {
        @Volatile var ultimoTrabalho: Thread? = null
        /** Quadros esperando (fila + não entregues ao codec) com a imagem já na tela: ~200 ms a 30 fps, como o nremoteplay. */
        const val LIMITE_ATRASO = 6
        /** Antes da primeira imagem: só um teto de segurança, o laço já guarda os quadros desde o IDR. */
        const val LIMITE_PARTIDA = 120
        /** Tentativas seguidas sem imagem até desistir da sessão. */
        const val MAX_FALHAS = 6
        const val SUBMETIDO = 0
        const val VAZIO = 1
        const val SEM_BUFFER = 2
    }

    override fun close() {
        rodando = false
        trabalho.interrupt()
        try { trabalho.join(1000) } catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        fila.clear()
        threadTela.quitSafely()
    }
}
