package dev.bembe.segundatela

import android.os.SystemClock
import android.util.Log
import dev.bembe.segundatela.protocolo.ErroProtocolo
import dev.bembe.segundatela.protocolo.Leitor
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Motivo
import dev.bembe.segundatela.protocolo.Protocolo
import dev.bembe.segundatela.protocolo.codificar
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import java.io.BufferedOutputStream
import java.io.EOFException
import java.io.IOException
import java.io.OutputStream
import java.net.ConnectException
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean

/** Para onde conectar. [jogo] é o nome anunciado (null quando o endereço foi digitado). */
data class Alvo(val ip: String, val porta: Int, val jogo: String?)

/** Números da sobreposição. */
data class Medidas(val fps: Int, val kbps: Int, val rttMs: Double?, val descartados: Int, val decodificador: String?)

sealed interface EventoSessao {
    data class BemVindo(val mensagem: Mensagem.BemVindo) : EventoSessao
    data class Estado(val estado: Int, val erro: Long) : EventoSessao
    data object PrimeiroQuadro : EventoSessao
    data class Numeros(val medidas: Medidas) : EventoSessao
    /** Resumo do atraso dos últimos 2 s (também vai para o logcat em [TAG_ATRASO]). */
    data class Atraso(val resumo: ResumoAtraso) : EventoSessao
    /** O motor do GamePad (thread da rede: tocar já, sem passar pela thread principal). */
    data class Vibrar(val mensagem: Mensagem.Vibrar) : EventoSessao

    /**
     * A sessão acabou. [motivoTchau] é o motivo do TCHAU do PS5 (null se a conexão caiu ou falhou);
     * [voluntario] = alguém deste lado pediu para sair (só [Sessao.encerrar]; a queda vista pelo vigia não conta);
     * [incompativel] = versão ou codec que um dos lados não conhece (não adianta tentar de novo).
     */
    data class Fim(
        val texto: String,
        val motivoTchau: Int?,
        val voluntario: Boolean,
        val viuVideo: Boolean,
        val incompativel: Boolean,
    ) : EventoSessao
}

/**
 * Uma conexão TCP com o PS5: OLA, BEMVINDO, depois VIDEO para o [decodificador] e TOQUE de volta. Toda a rede roda
 * em Dispatchers.IO; [enviar] só põe na fila e pode ser chamado da thread principal.
 */
class Sessao(
    private val alvo: Alvo,
    private val ola: Mensagem.Ola,
    private val decodificador: Decodificador,
    private val evento: (EventoSessao) -> Unit,
) {
    /** PING, PONG e afins. O toque vai à parte, em [toques], para a soltura nunca ser a mensagem perdida. */
    private val saida = Channel<Mensagem>(64)
    /**
     * TOQUE ainda não escrito, em ordem. Apertos seguidos viram um só (vale a posição mais nova) e, se a rede
     * travar, os mais velhos saem primeiro: o último estado, que pode ser a soltura, sempre fica.
     */
    private val toques = ArrayDeque<Mensagem.Toque>()
    /**
     * CONTROLE ainda não escrito, em ordem, na frente de tudo (é o que o jogador sente). Mudanças seguidas só de
     * analógico viram uma (vale a mais nova); uma mudança de botão nunca se perde.
     */
    private val controles = ArrayDeque<Mensagem.Controle>()
    /** Amostras dos sensores ainda não enviadas (o giroscópio do GamePad); nenhuma é juntada: o PS5 integra todas. */
    private val movimentos = ArrayDeque<Mensagem.AmostraMovimento>()
    /** Acorda o escritor quando há algo em [saida] ou em [toques]. */
    private val sinal = Channel<Unit>(Channel.CONFLATED)
    private val acabou = AtomicBoolean()
    private val socket = Socket()
    private val travaEscrita = Any()
    @Volatile private var fluxo: OutputStream? = null
    @Volatile private var ultimaAtividadeMs = SystemClock.elapsedRealtime()
    @Volatile private var bemvindo = false
    @Volatile private var viuVideo = false
    @Volatile private var bytesVideo = 0L
    @Volatile private var rttMs: Double? = null
    /** Motivo que o vigia ou o encerrar deixaram antes de fechar o socket. */
    @Volatile private var motivoLocal: String? = null
    /** Só o [encerrar] liga: o aparelho pediu para sair. O vigia deixa o texto mas não liga isto. */
    private val pediuSair = AtomicBoolean()
    /** O BEMVINDO chegou: antes dele o PS5 só espera o OLA, e o movimento não tem para onde ir. */
    @Volatile private var bemvindoVisto = false
    private val chavePedidaEm = java.util.concurrent.atomic.AtomicLong(0)
    private val chavesPedidas = java.util.concurrent.atomic.AtomicInteger(0)

    init {
        decodificador.aoPerderSequencia = ::pedirChave
    }
    private var trabalho: Job? = null
    /** Só existe quando o BEMVINDO diz que o jogo manda som. */
    @Volatile private var som: Som? = null

    fun iniciar(escopo: CoroutineScope) {
        trabalho = escopo.launch(Dispatchers.IO) { rodar(this) }
    }

    /** Põe uma mensagem na fila de saída (TOQUE, PONG...). Não bloqueia. */
    fun enviar(m: Mensagem) {
        if (acabou.get()) return
        if (m is Mensagem.Controle) {
            synchronized(controles) {
                val ultimo = controles.lastOrNull()
                if (ultimo != null && ultimo.botoes == m.botoes) controles.removeLast()
                controles.addLast(m)
                while (controles.size > MAX_CONTROLES) controles.removeFirst()
            }
        } else if (m is Mensagem.Toque) {
            synchronized(toques) {
                val ultimo = toques.lastOrNull()
                if (ultimo != null && ultimo.apertado && m.apertado) toques.removeLast()
                toques.addLast(m)
                while (toques.size > MAX_TOQUES) toques.removeFirst()
            }
        } else if (saida.trySend(m).isFailure) {
            Log.w(TAG, "Fila de saída cheia: ${m.javaClass.simpleName} descartado")
        }
        sinal.trySend(Unit)
    }

    /**
     * O decodificador perdeu a sequência: pede um quadro-chave ao PS5. Ele chama a cada quadro que joga fora até a
     * chave chegar; aqui vira no máximo um pedido a cada [INTERVALO_CHAVE_MS], então um pedido perdido se repete.
     */
    private fun pedirChave() {
        if (acabou.get() || !bemvindoVisto) return
        val agora = SystemClock.elapsedRealtime()
        val antes = chavePedidaEm.get()
        if (agora - antes < INTERVALO_CHAVE_MS || !chavePedidaEm.compareAndSet(antes, agora)) return
        val n = chavesPedidas.incrementAndGet()
        if (n <= 20 || n % 50 == 0) Log.i(TAG, "Sequência do vídeo perdida: quadro-chave pedido ao PS5 ($n na sessão)")
        enviar(Mensagem.PedirChave)
    }

    /** Uma amostra dos sensores, da thread deles. Não bloqueia; com a rede travada, as mais velhas caem. */
    fun enviarMovimento(a: Mensagem.AmostraMovimento) {
        if (acabou.get() || !bemvindoVisto) return
        synchronized(movimentos) {
            movimentos.addLast(a)
            while (movimentos.size > MAX_MOVIMENTOS) movimentos.removeFirst()
        }
        sinal.trySend(Unit)
    }

    /** O aparelho sai: TCHAU (motivo 6) e fecha. Seguro de chamar da thread principal. */
    fun encerrar(texto: String) {
        pediuSair.set(true)
        if (motivoLocal == null) motivoLocal = texto
        Thread {
            // sem conexão ainda (escrever devolve false): fecha já, o que também interrompe o connect
            if (escrever(Mensagem.Tchau(Motivo.APARELHO_SAIU))) esperarPs5Fechar()
            fechar()
        }.apply { name = "ST-Tchau" }.start()
    }

    /**
     * Fecha só o nosso lado e espera (até 1 s) o PS5 fechar o dele, o que ele faz ao ler o TCHAU: um close() com vídeo
     * ainda não lido manda RST e pode levar junto o TCHAU que não saiu.
     */
    private fun esperarPs5Fechar() {
        try { socket.shutdownOutput() } catch (_: Exception) {}
        val limite = SystemClock.elapsedRealtime() + 1000
        while (!acabou.get() && SystemClock.elapsedRealtime() < limite) Thread.sleep(10)
    }

    private suspend fun rodar(escopo: CoroutineScope) {
        var texto = "A conexão caiu"
        var motivoTchau: Int? = null
        var incompativel = false
        try {
            try {
                socket.tcpNoDelay = true
                socket.connect(InetSocketAddress(alvo.ip, alvo.porta), 3000)
            } catch (e: SocketTimeoutException) {
                throw Falha("O PS5 não atendeu em ${alvo.ip}:${alvo.porta}")
            } catch (e: ConnectException) {
                throw Falha("Não deu para conectar em ${alvo.ip}:${alvo.porta} (o jogo fechou a porta?)")
            }
            fluxo = BufferedOutputStream(socket.getOutputStream(), 4096)
            ultimaAtividadeMs = SystemClock.elapsedRealtime()
            escrever(ola)
            escopo.launch { escritor() }
            escopo.launch { vigia() }
            val leitor = Leitor(socket.getInputStream().buffered(64 * 1024))
            while (escopo.isActive) {
                val m = leitor.proxima() ?: break
                val chegadaUs = agoraUs()
                ultimaAtividadeMs = SystemClock.elapsedRealtime()
                when (m) {
                    is Mensagem.BemVindo -> {
                        if (bemvindo) continue
                        if (m.versao != Protocolo.VERSAO || (m.codec != Protocolo.CODEC_H264 && m.codec != Protocolo.CODEC_H265)) {
                            escrever(Mensagem.Tchau(Motivo.VERSAO))
                            incompativel = true
                            throw Falha("O PS5 respondeu com versão ${m.versao} e codec ${m.codec}, que este app não conhece")
                        }
                        bemvindo = true
                        bemvindoVisto = true
                        decodificador.configurar(m.largura, m.altura, m.codec)
                        if (m.audio == 1) {
                            // terminar() escreve acabou e lê som; aqui é o contrário: um dos dois fecha
                            val novo = Som()
                            som = novo
                            if (acabou.get()) novo.close()
                        }
                        evento(EventoSessao.BemVindo(m))
                        escopo.launch { medir() }
                        escopo.launch { medirAtraso() }
                    }
                    is Mensagem.Video -> {
                        if (!bemvindo) continue
                        viuVideo = true
                        bytesVideo += m.tamanho + Protocolo.CABECALHO_VIDEO + Protocolo.TAMANHO_CABECALHO
                        decodificador.entregar(m, chegadaUs)
                    }
                    is Mensagem.Audio -> if (bemvindo) som?.entregar(m)
                    is Mensagem.Ping -> {
                        enviar(Mensagem.Pong(m.valor))
                        // o PING do PS5 leva o relógio dele: base para acertar o nosso
                        decodificador.medidor.pingDoPs5(chegadaUs, m.valor)
                    }
                    is Mensagem.Pong -> {
                        val rtt = chegadaUs - m.valor
                        rttMs = rtt / 1000.0
                        decodificador.medidor.rtt(chegadaUs, rtt)
                    }
                    is Mensagem.Estado -> evento(EventoSessao.Estado(m.estado, m.erro))
                    is Mensagem.Vibrar -> if (bemvindo) evento(EventoSessao.Vibrar(m))
                    is Mensagem.Tchau -> {
                        motivoTchau = m.motivo
                        if (m.motivo == Motivo.VERSAO) incompativel = true
                        texto = Motivo.descrever(m.motivo) + if (m.erro != 0L) " (erro 0x%08x)".format(m.erro) else ""
                        break
                    }
                    else -> Unit // OLA, TOQUE e tipos novos: nada a fazer deste lado
                }
            }
        } catch (e: Falha) {
            texto = e.message ?: texto
        } catch (e: ErroProtocolo) {
            Log.w(TAG, "Protocolo: $e")
            texto = "Resposta inválida do PS5 (${e.message})"
        } catch (e: EOFException) {
            texto = "A conexão caiu no meio de uma mensagem"
        } catch (e: IOException) {
            Log.i(TAG, "Sessão: $e")
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // SecurityException sem a permissão de rede local, e afins: a sessão acaba sem derrubar o app
            Log.w(TAG, "Sessão: $e")
            texto = "Falha na conexão: ${e.message ?: e.javaClass.simpleName}"
        } finally {
            val local = motivoLocal
            if (local != null && motivoTchau == null && !incompativel) texto = local
            terminar(texto, motivoTchau, voluntario = pediuSair.get() && motivoTchau == null, incompativel)
        }
    }

    private suspend fun escritor() {
        for (u in sinal) {
            while (true) {
                val m: Mensagem = synchronized(controles) { controles.removeFirstOrNull() }
                    ?: synchronized(movimentos) {
                        if (movimentos.isEmpty()) null
                        else Mensagem.Movimento(List(minOf(movimentos.size, Protocolo.AMOSTRAS_MOVIMENTO)) { movimentos.removeFirst() })
                    }
                    ?: saida.tryReceive().getOrNull()
                    ?: synchronized(toques) { toques.removeFirstOrNull() }
                    ?: break
                if (!escrever(m)) return
            }
        }
    }

    /** PING a cada segundo para medir o RTT, e quedas sem aviso. */
    private suspend fun vigia() {
        var ultimoPing = 0L
        while (!acabou.get()) {
            delay(250)
            val agora = SystemClock.elapsedRealtime()
            if (bemvindo && agora - ultimoPing >= 1000) {
                ultimoPing = agora
                enviar(Mensagem.Ping(agoraUs()))
            }
            val parado = agora - ultimaAtividadeMs
            val limite = if (bemvindo) 5000 else 10_000
            if (parado > limite) {
                if (motivoLocal == null) motivoLocal = if (bemvindo) "O PS5 parou de responder (${limite / 1000} s sem dados)"
                else "O PS5 não respondeu (o encoder não foi liberado em ${limite / 1000} s)"
                fechar()
                break
            }
        }
    }

    private suspend fun medir() {
        var quadros = decodificador.renderizados.get()
        var bytes = bytesVideo
        var antes = SystemClock.elapsedRealtime()
        while (!acabou.get()) {
            delay(1000)
            val agora = SystemClock.elapsedRealtime()
            val q = decodificador.renderizados.get()
            val b = bytesVideo
            val dt = (agora - antes).coerceAtLeast(1)
            evento(EventoSessao.Numeros(Medidas(
                fps = ((q - quadros) * 1000 / dt).toInt(),
                kbps = ((b - bytes) * 8 / dt).toInt(),
                rttMs = rttMs,
                descartados = decodificador.descartados.get(),
                decodificador = decodificador.nomeDecodificador,
            )))
            quadros = q
            bytes = b
            antes = agora
        }
    }

    /** A cada 2 s: média, p95 e pior de cada trecho no logcat e no indicador. */
    private suspend fun medirAtraso() {
        decodificador.medidor.resumir() // descarta o que veio antes do primeiro quadro
        while (!acabou.get()) {
            delay(2000)
            val r = decodificador.medidor.resumir()
            registrarAtraso(r)
            evento(EventoSessao.Atraso(r))
        }
    }

    private fun escrever(m: Mensagem): Boolean {
        val f = fluxo ?: return false
        return try {
            synchronized(travaEscrita) {
                // a hora do PING é a da escrita no socket, não a da fila: o RTT não inclui a espera pelo escritor
                val msg = when (m) {
                    is Mensagem.Ping -> Mensagem.Ping(agoraUs())
                    // CONTROLE no relógio do PS5: o instante do aperto e o da escrita (0 sem o relógio acertado)
                    is Mensagem.Controle -> decodificador.medidor.deslocamentoAtual()?.let { d ->
                        m.copy(eventoUs = m.eventoUs - d, envioUs = agoraUs() - d)
                    } ?: m.copy(eventoUs = 0, envioUs = 0)
                    else -> m
                }
                f.write(msg.codificar())
                f.flush()
            }
            true
        } catch (e: IOException) {
            false
        }
    }

    private fun fechar() {
        try { socket.close() } catch (_: IOException) {}
    }

    private fun terminar(texto: String, motivoTchau: Int?, voluntario: Boolean, incompativel: Boolean) {
        if (!acabou.compareAndSet(false, true)) return
        saida.close()
        sinal.close()
        som?.close()
        som = null
        fechar()
        trabalho?.cancel()
        Log.i(TAG, "Sessão com ${alvo.ip}:${alvo.porta} terminou: $texto")
        evento(EventoSessao.Fim(texto, motivoTchau, voluntario, viuVideo, incompativel))
    }

    private class Falha(mensagem: String) : Exception(mensagem)

    companion object {
        /** Teto de TOQUE pendente com a rede travada (cada toque rápido rende aperto + soltura). */
        private const val MAX_TOQUES = 16
        /** Teto de CONTROLE pendente com a rede travada. */
        private const val MAX_CONTROLES = 64
        /** Um pedido de quadro-chave por vez: o PS5 responde no quadro seguinte (33 ms a 30 fps). */
        private const val INTERVALO_CHAVE_MS = 200L
        /** Teto de amostras de movimento pendentes (uns 300 ms a 200 Hz). */
        private const val MAX_MOVIMENTOS = 64
    }
}

internal fun formatarMedidas(m: Medidas): String {
    val br = Locale.forLanguageTag("pt-BR")
    val rtt = m.rttMs?.let { String.format(br, "RTT %.1f ms", it) } ?: "RTT —"
    return String.format(br, "%d fps · %,d kbit/s · %s", m.fps, m.kbps, rtt) +
        if (m.descartados > 0) " · ${m.descartados} descartados" else ""
}
