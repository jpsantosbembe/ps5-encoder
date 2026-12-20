package dev.bembe.segundatela.protocolo

/**
 * Acerta o relógio do PS5 com o do aparelho pelo PING (PROTOCOLO.md, seção PING). Tudo em µs.
 *
 * - PING do PS5: `d = chegada_local − valor` (o atraso de ida mais a diferença entre os relógios);
 * - PONG do próprio PING: `rtt = agora − valor`.
 *
 * Com `d_min` e `rtt_min` da janela, `deslocamento ≈ d_min − rtt_min / 2`, e um instante do PS5 no relógio local é
 * `instante + deslocamento`. O mínimo pega a amostra que menos esperou em fila; a janela deixa o relógio derivar.
 * Não é thread-safe: chame de uma thread só (ou sincronize por fora).
 */
class AcertoRelogio(private val janelaUs: Long = 10_000_000L) {
    private val ds = ArrayDeque<Pair<Long, Long>>()
    private val rtts = ArrayDeque<Pair<Long, Long>>()

    /** PING do PS5 com [valorPs5Us] chegou em [chegadaLocalUs]. */
    fun pingDoPs5(chegadaLocalUs: Long, valorPs5Us: Long) = guardar(ds, chegadaLocalUs, chegadaLocalUs - valorPs5Us)

    /** PONG do próprio PING: [rttUs] medido em [agoraLocalUs]. */
    fun rtt(agoraLocalUs: Long, rttUs: Long) {
        if (rttUs >= 0) guardar(rtts, agoraLocalUs, rttUs)
    }

    /** Menor RTT da janela, ou null sem amostra. */
    val rttMinUs: Long? get() = rtts.minOfOrNull { it.second }

    /** Deslocamento PS5 → aparelho, ou null enquanto falta PING do PS5 ou PONG na janela. */
    val deslocamentoUs: Long?
        get() {
            val d = ds.minOfOrNull { it.second } ?: return null
            val r = rttMinUs ?: return null
            return d - r / 2
        }

    /** Tira da janela as amostras mais velhas que ela (também sem amostra nova: PONGs que pararam não valem mais). */
    fun expirar(agoraLocalUs: Long) {
        aparar(ds, agoraLocalUs)
        aparar(rtts, agoraLocalUs)
    }

    private fun guardar(fila: ArrayDeque<Pair<Long, Long>>, agora: Long, valor: Long) {
        fila.addLast(agora to valor)
        aparar(fila, agora)
    }

    private fun aparar(fila: ArrayDeque<Pair<Long, Long>>, agora: Long) {
        while (fila.isNotEmpty() && agora - fila.first().first > janelaUs) fila.removeFirst()
    }
}

/** Média, p95 e pior de uma janela de medidas, em µs. */
data class Resumo(val n: Int, val mediaUs: Long, val p95Us: Long, val piorUs: Long)

/** Junta medidas (µs) até alguém pedir o [resumir], que devolve o resumo e esvazia. Thread-safe. */
class Janela(private val capacidade: Int = 4096) {
    private val valores = LongArray(capacidade)
    private var n = 0

    @Synchronized fun por(valorUs: Long) {
        if (n < capacidade) valores[n++] = valorUs
    }

    /** null se nada foi medido desde o último resumo. */
    @Synchronized fun resumir(): Resumo? {
        if (n == 0) return null
        val ordenados = valores.copyOf(n).also { it.sort() }
        val resumo = Resumo(
            n = n,
            mediaUs = ordenados.sum() / n,
            p95Us = ordenados[((n - 1) * 95 + 50) / 100],
            piorUs = ordenados[n - 1],
        )
        n = 0
        return resumo
    }
}
