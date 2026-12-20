package dev.bembe.segundatela.protocolo

import kotlin.math.roundToInt

/** Retângulo do vídeo dentro da view, em pixels da view. */
data class Retangulo(val esquerda: Float, val topo: Float, val largura: Float, val altura: Float) {
    val vazio get() = largura <= 0f || altura <= 0f

    fun contem(x: Float, y: Float) = x >= esquerda && x <= esquerda + largura && y >= topo && y <= topo + altura

    companion object {
        /** Vídeo [larguraVideo]x[alturaVideo] encaixado no centro da view com o aspecto preservado (letterbox). */
        fun encaixar(larguraView: Float, alturaView: Float, larguraVideo: Int, alturaVideo: Int): Retangulo {
            if (larguraView <= 0f || alturaView <= 0f || larguraVideo <= 0 || alturaVideo <= 0)
                return Retangulo(0f, 0f, 0f, 0f)
            val escala = minOf(larguraView / larguraVideo, alturaView / alturaVideo)
            val l = larguraVideo * escala
            val a = alturaVideo * escala
            return Retangulo((larguraView - l) / 2f, (alturaView - a) / 2f, l, a)
        }
    }
}

/**
 * Transforma o toque da tela em mensagens TOQUE, um dedo só.
 *
 * - O dedo que desce fora do vídeo é ignorado (nem desce, nem sobe).
 * - O dedo que desceu dentro e arrasta para fora é preso à borda.
 * - Só manda quando muda; com o dedo parado e apertado, repete a cada [repeticaoMs] (o PS5 solta sozinho depois
 *   de 1 s sem mensagem).
 */
class GeradorToque(private val repeticaoMs: Long = 100) {
    private var apertado = false
    private var ultimoX = -1
    private var ultimoY = -1
    private var ultimoEnvioMs = 0L

    val ativo get() = apertado

    fun descer(px: Float, py: Float, video: Retangulo, agoraMs: Long): Mensagem.Toque? {
        if (video.vazio || !video.contem(px, py)) return null
        val (x, y) = converter(px, py, video)
        apertado = true
        return enviar(x, y, agoraMs)
    }

    fun mover(px: Float, py: Float, video: Retangulo, agoraMs: Long): Mensagem.Toque? {
        if (!apertado || video.vazio) return null
        val (x, y) = converter(px, py, video)
        if (x == ultimoX && y == ultimoY) return null
        return enviar(x, y, agoraMs)
    }

    /** Dedo saiu (ou o gesto foi cancelado): solta na última posição. */
    fun subir(agoraMs: Long): Mensagem.Toque? {
        if (!apertado) return null
        apertado = false
        ultimoEnvioMs = agoraMs
        return Mensagem.Toque(false, ultimoX, ultimoY)
    }

    /** Chamar periodicamente: repete a posição com o dedo parado e apertado. */
    fun repetir(agoraMs: Long): Mensagem.Toque? {
        if (!apertado || agoraMs - ultimoEnvioMs < repeticaoMs) return null
        ultimoEnvioMs = agoraMs
        return Mensagem.Toque(true, ultimoX, ultimoY)
    }

    private fun enviar(x: Int, y: Int, agoraMs: Long): Mensagem.Toque {
        ultimoX = x
        ultimoY = y
        ultimoEnvioMs = agoraMs
        return Mensagem.Toque(true, x, y)
    }

    companion object {
        /** Pixels da view para 0..65535 na imagem, presos à borda do vídeo. */
        fun converter(px: Float, py: Float, video: Retangulo): Pair<Int, Int> {
            val fx = ((px - video.esquerda) / video.largura).coerceIn(0f, 1f)
            val fy = ((py - video.topo) / video.altura).coerceIn(0f, 1f)
            return (fx * Protocolo.TOQUE_MAXIMO).roundToInt() to (fy * Protocolo.TOQUE_MAXIMO).roundToInt()
        }
    }
}
