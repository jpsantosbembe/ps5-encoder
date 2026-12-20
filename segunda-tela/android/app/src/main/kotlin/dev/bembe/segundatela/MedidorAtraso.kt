package dev.bembe.segundatela

import android.util.Log
import dev.bembe.segundatela.protocolo.AcertoRelogio
import dev.bembe.segundatela.protocolo.Janela
import dev.bembe.segundatela.protocolo.Resumo
import java.util.Locale

/** Tag do logcat com o resumo do atraso a cada 2 s (`adb logcat -s SegundaTela.atraso`). */
internal const val TAG_ATRASO = "SegundaTela.atraso"

/** Agora no relógio do aparelho, em µs. System.nanoTime é o CLOCK_MONOTONIC, o mesmo do onFrameRendered. */
internal fun agoraUs() = System.nanoTime() / 1000

/**
 * Resumo de uma janela de medidas, tudo no relógio do aparelho:
 * - [rede]: chegada − (instante do VIDEO + deslocamento) = PS5 (captura, codificação) + rede;
 * - [dec]: saída do decodificador − chegada;
 * - [tela]: exibição (onFrameRendered) − chegada;
 * - [total]: exibição − (instante + deslocamento), de ponta a ponta.
 * [rede] e [total] só existem com o relógio acertado (PING do PS5 e PONG do nosso PING na janela).
 */
data class ResumoAtraso(
    val rede: Resumo?,
    val dec: Resumo?,
    val tela: Resumo?,
    val total: Resumo?,
    val rttUs: Long?,
    val deslocamentoUs: Long?,
)

/** Mede o atraso de cada quadro em quatro trechos. Chamado de várias threads (rede, vídeo, render, vigia). */
class MedidorAtraso {
    private val relogio = AcertoRelogio()
    private val rede = Janela()
    private val dec = Janela()
    private val tela = Janela()
    private val total = Janela()
    /** pts (= hora de chegada, µs) → instante do PS5, para o quadro que ainda não foi exibido. */
    private val instantes = LinkedHashMap<Long, Long>()

    @Synchronized fun pingDoPs5(chegadaUs: Long, valorPs5Us: Long) = relogio.pingDoPs5(chegadaUs, valorPs5Us)

    @Synchronized fun rtt(agoraUs: Long, rttUs: Long) = relogio.rtt(agoraUs, rttUs)

    @Synchronized private fun deslocamento(): Long? = relogio.deslocamentoUs

    /** Relógio do aparelho − relógio do PS5 (µs), ou null sem acerto ainda: o CONTROLE vai no relógio do PS5. */
    fun deslocamentoAtual(): Long? = deslocamento()

    /** Um VIDEO chegou inteiro. [chegadaUs] também é o pts dele no codec. */
    fun chegou(chegadaUs: Long, instanteUs: Long) {
        deslocamento()?.let { rede.por(chegadaUs - (instanteUs + it)) }
        synchronized(instantes) {
            instantes[chegadaUs] = instanteUs
            // quadro descartado nunca é exibido: a lista não cresce sem fim
            if (instantes.size > 240) instantes.remove(instantes.keys.first())
        }
    }

    /** O quadro de pts [chegadaUs] saiu do decodificador em [agoraUs]. */
    fun decodificado(chegadaUs: Long, agoraUs: Long) = dec.por(agoraUs - chegadaUs)

    /** O quadro de pts [chegadaUs] foi para a tela em [telaUs]. */
    fun naTela(chegadaUs: Long, telaUs: Long) {
        tela.por(telaUs - chegadaUs)
        val instante = synchronized(instantes) { instantes.remove(chegadaUs) } ?: return
        deslocamento()?.let { total.por(telaUs - (instante + it)) }
    }

    /** Resumo da janela desde a última chamada (e já esvazia). */
    fun resumir(): ResumoAtraso {
        val (rtt, desl) = synchronized(this) {
            relogio.expirar(agoraUs())
            relogio.rttMinUs to relogio.deslocamentoUs
        }
        return ResumoAtraso(rede.resumir(), dec.resumir(), tela.resumir(), total.resumir(), rtt, desl)
    }
}

private val BR = Locale.forLanguageTag("pt-BR")

private fun ms(us: Long) = String.format(BR, "%.1f", us / 1000.0)

/** Linha do logcat: média/p95/pior de cada trecho, em ms. */
internal fun registrarAtraso(r: ResumoAtraso) {
    fun trecho(nome: String, s: Resumo?) =
        if (s == null) "$nome —" else "$nome ${ms(s.mediaUs)}/${ms(s.p95Us)}/${ms(s.piorUs)}"
    Log.i(TAG_ATRASO, listOf(
        trecho("total", r.total), trecho("ps5+rede", r.rede), trecho("dec", r.dec), trecho("tela", r.tela),
        "quadros ${r.tela?.n ?: 0}",
        "rtt_min ${r.rttUs?.let(::ms) ?: "—"}",
        "desloc ${r.deslocamentoUs?.let { "%d µs".format(it) } ?: "—"}",
    ).joinToString(" · ") + " (ms média/p95/pior)")
}

/** Indicador do canto: médias em ms ("atraso 85 ms · rede 6 · dec 9 · tela 20"). */
internal fun formatarAtraso(r: ResumoAtraso): String {
    fun m(s: Resumo?) = s?.let { (it.mediaUs / 1000.0).let { v -> String.format(BR, "%.0f", v) } } ?: "—"
    val total = if (r.total != null) "atraso ${m(r.total)} ms" else "atraso — (acertando relógio)"
    return "$total · rede ${m(r.rede)} · dec ${m(r.dec)} · tela ${m(r.tela)}"
}
