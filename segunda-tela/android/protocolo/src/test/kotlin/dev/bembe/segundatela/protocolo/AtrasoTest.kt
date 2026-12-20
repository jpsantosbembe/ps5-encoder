package dev.bembe.segundatela.protocolo

import kotlin.test.*

class AtrasoTest {
    @Test fun relogioAcertadoPeloMinimo() {
        // relógio do PS5 = local − 5 s; ida 3 ms (com fila de até +7 ms), rtt 6 ms (com fila de até +10 ms)
        val diferenca = 5_000_000L
        val r = AcertoRelogio()
        assertNull(r.deslocamentoUs, "sem amostra")
        var local = 100_000_000L
        for (i in 0 until 10) {
            val fila = (i * 7_000L) % 7_001L
            val enviadoPs5 = local - diferenca
            r.pingDoPs5(local + 3_000 + fila, enviadoPs5)
            if (i == 0) assertNull(r.deslocamentoUs, "só com PING do PS5 ainda não dá")
            r.rtt(local, 6_000 + (i % 3) * 5_000L)
            local += 1_000_000
        }
        // d_min = 5 s + 3 ms; rtt_min/2 = 3 ms → deslocamento = 5 s exatos
        assertEquals(diferenca, r.deslocamentoUs)
        assertEquals(6_000L, r.rttMinUs)
    }

    @Test fun janelaEsqueceAmostraVelha() {
        val r = AcertoRelogio(janelaUs = 10_000_000L)
        r.pingDoPs5(0, 0)              // d = 0, velho
        r.rtt(0, 1_000)                // rtt 1 ms, velho
        r.pingDoPs5(20_000_000, 19_990_000) // d = 10 ms
        r.rtt(20_000_000, 4_000)
        assertEquals(4_000L, r.rttMinUs)
        assertEquals(10_000L - 2_000L, r.deslocamentoUs)
    }

    @Test fun resumoDaJanela() {
        val j = Janela()
        assertNull(j.resumir())
        for (v in 1..100) j.por(v * 1000L)
        val s = assertNotNull(j.resumir())
        assertEquals(100, s.n)
        assertEquals(50_500L, s.mediaUs)
        assertEquals(95_000L, s.p95Us)
        assertEquals(100_000L, s.piorUs)
        assertNull(j.resumir(), "esvazia depois do resumo")
        j.por(7)
        assertEquals(Resumo(1, 7, 7, 7), j.resumir())
    }
}
