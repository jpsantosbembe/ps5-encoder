package dev.bembe.segundatela

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Process
import android.util.Log
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Protocolo
import java.io.Closeable
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread

/**
 * Toca o AUDIO do PS5 (PCM s16le estéreo 48 kHz, o alto-falante do GamePad) com o menor atraso possível.
 *
 * [entregar] roda na thread da rede e nunca bloqueia: só põe o bloco na fila e, se a fila passar de [MAX_FILA_MS],
 * joga fora os blocos mais velhos (atraso é pior que um estalo). Uma thread própria escreve no AudioTrack; sem dado
 * e com o AudioTrack quase vazio, escreve um pouco de silêncio para ele não parar.
 *
 * O atraso que conta é a fila mais o que já está no AudioTrack: depois de um soluço do Wi-Fi os blocos atrasados
 * chegam juntos, e escrever todos deixaria o som atrasado até o fim da sessão (e cada soluço somaria). Se o total
 * passa de [ALVO_MS] por mais de [TOLERANCIA_MS], os blocos são jogados fora até voltar ao alvo. Se o AudioTrack der
 * erro (o audioserver reiniciou, por exemplo), ele é recriado.
 */
class Som : Closeable {
    private val fila = LinkedBlockingQueue<Mensagem.Audio>()
    private val bytesNaFila = AtomicInteger()
    @Volatile private var rodando = true

    /** Blocos jogados fora por atraso. */
    val descartados = AtomicInteger()

    private val trabalho = thread(name = "ST-Som") {
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO)
        var falhas = 0
        try {
            while (rodando && falhas < MAX_RECRIACOES) {
                val ok = try {
                    tocar()
                } catch (e: InterruptedException) {
                    throw e
                } catch (e: Exception) {
                    Log.w(TAG, "Som: $e")
                    false
                }
                if (ok || !rodando) break
                falhas++
                Log.w(TAG, "Som: recriando o AudioTrack (tentativa $falhas de $MAX_RECRIACOES)")
                Thread.sleep(200)
            }
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
        }
        if (rodando) {
            Log.w(TAG, "Som desistiu depois de $falhas falhas do AudioTrack")
            rodando = false
            fila.clear()
            bytesNaFila.set(0)
        }
    }

    /** Thread da rede. Não bloqueia. */
    fun entregar(a: Mensagem.Audio) {
        if (!rodando || a.tamanho <= 0) return
        fila.offer(a)
        var total = bytesNaFila.addAndGet(a.tamanho)
        while (total > MAX_FILA_BYTES) {
            val velho = fila.poll() ?: break
            total = bytesNaFila.addAndGet(-velho.tamanho)
            descartados.incrementAndGet()
        }
    }

    /** true: parou porque a sessão acabou; false: o AudioTrack deu erro (recriar). */
    private fun tocar(): Boolean {
        val formato = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(Protocolo.AUDIO_TAXA)
            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
            .build()
        val minimo = AudioTrack.getMinBufferSize(Protocolo.AUDIO_TAXA, AudioFormat.CHANNEL_OUT_STEREO,
            AudioFormat.ENCODING_PCM_16BIT).coerceAtLeast(BYTES_POR_QUADRO * 256)
        val track = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                .build())
            .setAudioFormat(formato)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setBufferSizeInBytes(minimo)
            .build()
        val silencio = ByteArray(SILENCIO_QUADROS * BYTES_POR_QUADRO)
        // o AudioTrack quase vazio (menos que isto) recebe silêncio quando não há dado
        val nivelMinimo = SILENCIO_QUADROS
        var escritos = 0 // quadros escritos, em Int de propósito: a cabeça de reprodução também dá a volta em 32 bits
        var acimaDesde = 0L // nanoTime em que o atraso total passou do alvo (0 = está no alvo)
        Log.i(TAG, "Som: AudioTrack ${track.bufferSizeInFrames} quadros de buffer, " +
            "modo ${track.performanceMode} (baixa latência = ${AudioTrack.PERFORMANCE_MODE_LOW_LATENCY})")
        try {
            track.play()
            while (rodando) {
                val a = fila.poll(2, TimeUnit.MILLISECONDS)
                if (a != null) {
                    val naFila = bytesNaFila.addAndGet(-a.tamanho) / BYTES_POR_QUADRO
                    val n = (a.tamanho / BYTES_POR_QUADRO) * BYTES_POR_QUADRO
                    val total = (escritos - track.playbackHeadPosition) + naFila + n / BYTES_POR_QUADRO
                    if (total > ALVO_QUADROS) {
                        val agora = System.nanoTime()
                        if (acimaDesde == 0L) acimaDesde = agora
                        if (agora - acimaDesde > TOLERANCIA_NS) {
                            descartados.incrementAndGet()
                            continue
                        }
                    } else {
                        acimaDesde = 0L
                    }
                    if (escreverTudo(track, a.buffer, a.inicio, n)) escritos += n / BYTES_POR_QUADRO else return false
                    continue
                }
                val nivel = escritos - track.playbackHeadPosition
                if (nivel < nivelMinimo) {
                    if (escreverTudo(track, silencio, 0, silencio.size)) escritos += SILENCIO_QUADROS else return false
                }
            }
            return true
        } finally {
            try { track.pause(); track.flush() } catch (_: Exception) {}
            track.release()
        }
    }

    /** Escrita bloqueante (só esta thread espera). false se o AudioTrack deu erro. */
    private fun escreverTudo(track: AudioTrack, dados: ByteArray, inicio: Int, tamanho: Int): Boolean {
        var feito = 0
        while (feito < tamanho && rodando) {
            val n = track.write(dados, inicio + feito, tamanho - feito, AudioTrack.WRITE_BLOCKING)
            if (n < 0) {
                Log.w(TAG, "Som: AudioTrack.write devolveu $n")
                return false
            }
            feito += n
        }
        return true
    }

    override fun close() {
        rodando = false
        trabalho.interrupt()
        try { trabalho.join(500) } catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        fila.clear()
    }

    private companion object {
        const val BYTES_POR_QUADRO = 2 * Protocolo.AUDIO_CANAIS
        /** Teto da fila: o que passar disso é atraso, e sai pelos blocos mais velhos. */
        const val MAX_FILA_MS = 60
        const val MAX_FILA_BYTES = Protocolo.AUDIO_TAXA / 1000 * MAX_FILA_MS * BYTES_POR_QUADRO
        /** Atraso total (fila + AudioTrack) aceito; acima disso por mais de [TOLERANCIA_MS], os blocos saem. */
        const val ALVO_MS = 40
        const val ALVO_QUADROS = Protocolo.AUDIO_TAXA / 1000 * ALVO_MS
        const val TOLERANCIA_MS = 200
        const val TOLERANCIA_NS = TOLERANCIA_MS * 1_000_000L
        const val MAX_RECRIACOES = 5
        /** 2,5 ms de silêncio por vez quando falta dado. */
        const val SILENCIO_QUADROS = Protocolo.AUDIO_TAXA / 400
    }
}
