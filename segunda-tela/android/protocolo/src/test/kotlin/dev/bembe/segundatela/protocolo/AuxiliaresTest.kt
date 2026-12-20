package dev.bembe.segundatela.protocolo

import kotlin.test.*

class AuxiliaresTest {
    @Test fun parametrosDoIdr() {
        val sps = byteArrayOf(0, 0, 0, 1, 0x67, 0x64, 0, 0x1f)
        val pps = byteArrayOf(0, 0, 0, 1, 0x68, 0xee.toByte(), 0x3c)
        val idr = byteArrayOf(0, 0, 1, 0x65, 0x88.toByte(), 0, 0, 3, 1)
        val quadro = sps + pps + idr
        val nals = AnnexB.nals(quadro)
        assertEquals(listOf(7, 8, 5), nals.map { it.tipo })
        val (a, b) = assertNotNull(AnnexB.parametros(quadro))
        assertContentEquals(sps, a)
        assertContentEquals(pps, b)
        assertNull(AnnexB.parametros(idr), "P/IDR sem SPS")
        // dentro do buffer de uma mensagem VIDEO (quadro depois de 16 bytes)
        val v = Mensagem.Video(0, 0, true, ByteArray(16) + quadro, 16)
        assertContentEquals(sps, AnnexB.parametros(v.buffer, v.inicio, v.inicio + v.tamanho)?.first)
    }

    @Test fun encaixeComLetterbox() {
        // 960x540 (16:9) numa tela 2340x1080 (19,5:9): barras dos lados
        val r = Retangulo.encaixar(2340f, 1080f, 960, 540)
        assertEquals(1920f, r.largura)
        assertEquals(1080f, r.altura)
        assertEquals(210f, r.esquerda)
        assertEquals(0f, r.topo)
        // 4:3 numa tela 16:10 alta: barras em cima e embaixo não, dos lados sim; 16:9 em 4:3: em cima e embaixo
        val t = Retangulo.encaixar(1600f, 1200f, 1920, 1080)
        assertEquals(1600f, t.largura)
        assertEquals(900f, t.altura)
        assertEquals(150f, t.topo)
        assertTrue(Retangulo.encaixar(0f, 100f, 960, 540).vazio)
    }

    @Test fun toqueNoVideo() {
        val r = Retangulo.encaixar(2340f, 1080f, 960, 540)
        val g = GeradorToque()
        assertNull(g.descer(100f, 500f, r, 0), "fora do vídeo: ignorado")
        assertNull(g.subir(10), "nada a soltar")
        assertEquals(Mensagem.Toque(true, 0, 0), g.descer(210f, 0f, r, 1000))
        assertNull(g.mover(210f, 0f, r, 1010), "mesma posição: não repete no move")
        assertEquals(Mensagem.Toque(true, 32768, 32768), g.mover(210f + 960f, 540f, r, 1020))
        assertEquals(Mensagem.Toque(true, 65535, 65535), g.mover(5000f, 5000f, r, 1030), "arrastou para fora: borda")
        assertNull(g.repetir(1100), "só 70 ms desde o último")
        assertEquals(Mensagem.Toque(true, 65535, 65535), g.repetir(1130))
        assertNull(g.repetir(1200))
        assertEquals(Mensagem.Toque(true, 65535, 65535), g.repetir(1230))
        assertEquals(Mensagem.Toque(false, 65535, 65535), g.subir(1240))
        assertNull(g.repetir(2000), "solto: não repete")
        assertNull(g.mover(300f, 300f, r, 2000), "move sem dedo apertado")
    }
}
