package dev.bembe.segundatela.protocolo

import java.io.ByteArrayInputStream
import java.io.EOFException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.test.*

/** Bytes montados à mão, campo a campo, como o `struct.pack('<...')` do lado do PS5/Python. */
private fun le(n: Int): ByteBuffer = ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN)

private fun mensagem(tipo: Int, flags: Int, corpo: ByteArray): ByteArray =
    le(8 + corpo.size).put(tipo.toByte()).put(flags.toByte()).putShort(0).putInt(corpo.size).put(corpo).array()

private fun nome(texto: String, n: Int) = texto.toByteArray().copyOf(n)

private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }

/** Entrega no máximo [pedaco] bytes por read(), como um TCP picotado. */
private class Picotado(private val dados: ByteArray, private val pedaco: Int) : InputStream() {
    private var pos = 0
    override fun read(): Int = if (pos < dados.size) dados[pos++].toInt() and 0xff else -1
    override fun read(b: ByteArray, off: Int, len: Int): Int {
        if (pos >= dados.size) return -1
        val n = minOf(len, pedaco, dados.size - pos)
        dados.copyInto(b, off, pos, pos + n)
        pos += n
        return n
    }
}

class ProtocoloTest {
    @Test fun anuncioLido() {
        val pacote = le(80).put("STLA".toByteArray()).putShort(1).putShort(51234.toShort()).putShort(960)
            .putShort(540).putShort(1).putShort(0).put(nome("The Legend of Zelda: Wind Waker HD", 64)).array()
        val a = assertNotNull(Anuncio.ler(pacote))
        assertEquals(1, a.versao)
        assertEquals(51234, a.porta) // u16 acima de 32767
        assertEquals(960, a.largura)
        assertEquals(540, a.altura)
        assertTrue(a.ocupado)
        assertEquals("The Legend of Zelda: Wind Waker HD", a.jogo)
        assertContentEquals(pacote, a.codificar())
        assertFalse(a.copy(flags = 2).ocupado)
    }

    @Test fun anuncioDeOutroProtocoloIgnorado() {
        val bom = Anuncio(1, 40000, 960, 540, 0, "Jogo").codificar()
        assertNotNull(Anuncio.ler(bom))
        assertNull(Anuncio.ler(bom.copyOf(79)), "curto")
        assertNull(Anuncio.ler(bom.copyOf().also { it[0] = 'X'.code.toByte() }), "mágico")
        assertNull(Anuncio.ler(bom.copyOf().also { it[4] = 2 }), "versão")
        assertNull(Anuncio.ler(bom.copyOf().also { it[6] = 0; it[7] = 0 }), "porta zero")
        // pacote maior (versão futura com mais campos no fim) ainda é aceito
        assertEquals("Jogo", Anuncio.ler(bom + ByteArray(20))?.jogo)
        // nome sem terminador ocupando os 64 bytes
        val cheio = bom.copyOf().also { "x".repeat(64).toByteArray().copyInto(it, 16) }
        assertEquals("x".repeat(64), Anuncio.ler(cheio)?.jogo)
    }

    @Test fun olaNoFormato() {
        val ola = Mensagem.Ola(2340, 1080, "Galaxy S25 Ultra").codificar()
        val esperado = mensagem(1, 0, le(44).putShort(1).putShort(2340).putShort(1080).putShort(0).putInt(0)
            .put(nome("Galaxy S25 Ultra", 32)).array())
        assertEquals(esperado.hex(), ola.hex())
        assertEquals(52, ola.size)
        val volta = Leitor(ByteArrayInputStream(ola)).proxima()
        assertEquals(Mensagem.Ola(2340, 1080, "Galaxy S25 Ultra"), volta)
    }

    @Test fun olaCortaNomeLongoSemPartirCaractere() {
        val longo = "Aparelho do João " + "é".repeat(20)
        val corpo = Mensagem.Ola(1, 1, longo).codificar().copyOfRange(8 + 12, 8 + 44)
        assertEquals(0, corpo[31].toInt(), "sempre terminado em zero")
        val texto = String(corpo, 0, corpo.indexOf(0), Charsets.UTF_8)
        assertTrue(longo.startsWith(texto))
        assertFalse(texto.contains('\uFFFD'))
    }

    @Test fun bemvindo() {
        val bytes = mensagem(2, 0, le(76).putShort(1).putShort(1).putShort(960).putShort(540).putShort(60)
            .putShort(0).put(nome("Wind Waker HD", 64)).array())
        val m = assertNotNull(Leitor(ByteArrayInputStream(bytes)).proxima())
        assertEquals(Mensagem.BemVindo(1, Protocolo.CODEC_H264, 960, 540, 60, "Wind Waker HD"), m)
        assertContentEquals(bytes, m.codificar())
    }

    @Test fun video() {
        val quadro = byteArrayOf(0, 0, 0, 1, 0x67, 1, 2, 0, 0, 0, 1, 0x68, 3, 0, 0, 1, 0x65, 9, 9, 9)
        val corpo = le(16 + quadro.size).putInt(0xfffffffe.toInt()).putInt(0).putLong(123_456_789_012L)
            .put(quadro).array()
        val bytes = mensagem(3, 1, corpo)
        val v = assertIs<Mensagem.Video>(Leitor(ByteArrayInputStream(bytes)).proxima())
        assertEquals(0xfffffffeL, v.numero, "u32 sem sinal")
        assertEquals(123_456_789_012L, v.instanteUs)
        assertTrue(v.chave)
        assertContentEquals(quadro, v.quadro())
        assertEquals(16, v.inicio)
        assertContentEquals(bytes, v.codificar())

        val p = assertIs<Mensagem.Video>(Leitor(ByteArrayInputStream(mensagem(3, 0, corpo))).proxima())
        assertFalse(p.chave)
    }

    @Test fun bemvindoComAudio() {
        val bytes = mensagem(2, 0, le(76).putShort(1).putShort(1).putShort(960).putShort(540).putShort(30)
            .putShort(1).put(nome("Wind Waker HD", 64)).array())
        val m = assertIs<Mensagem.BemVindo>(Leitor(ByteArrayInputStream(bytes)).proxima())
        assertEquals(1, m.audio)
        assertContentEquals(bytes, m.codificar())
    }

    @Test fun audio() {
        // 480 amostras estéreo s16le = 1920 bytes, como o PS5 manda (10 ms)
        val pcm = le(1920).apply { for (i in 0 until 480) putShort((i * 7).toShort()).putShort((-i).toShort()) }.array()
        val corpo = le(16 + pcm.size).putInt(0xfffffff0.toInt()).putInt(480).putLong(987_654_321L).put(pcm).array()
        val bytes = mensagem(9, 0, corpo)
        val a = assertIs<Mensagem.Audio>(Leitor(ByteArrayInputStream(bytes)).proxima())
        assertEquals(Tipo.AUDIO, a.tipo)
        assertEquals(0xfffffff0L, a.numero, "u32 sem sinal")
        assertEquals(480, a.amostras)
        assertEquals(987_654_321L, a.instanteUs)
        assertEquals(16, a.inicio)
        assertEquals(1920, a.tamanho)
        assertContentEquals(pcm, a.pcm())
        assertContentEquals(bytes, a.codificar())
        // cabeçalho do AUDIO incompleto é erro, não tipo desconhecido
        assertFailsWith<ErroProtocolo> { Leitor(ByteArrayInputStream(mensagem(9, 0, ByteArray(10)))).proxima() }
    }

    @Test fun toque() {
        assertEquals(mensagem(4, 1, le(4).putShort(0).putShort(65535.toShort()).array()).hex(),
            Mensagem.Toque(true, 0, 65535).codificar().hex())
        assertEquals("04000000040000003412ffff", Mensagem.Toque(false, 0x1234, 70000).codificar().hex(),
            "solto, e coordenada presa a 65535")
        val volta = Leitor(ByteArrayInputStream(Mensagem.Toque(true, 40000, 123).codificar())).proxima()
        assertEquals(Mensagem.Toque(true, 40000, 123), volta)
    }

    @Test fun controleMovimentoVibrarPedirChavePeloLeitor() {
        // os tipos novos passam pelo Leitor (que já pulou o VIBRAR como desconhecido: o celular nunca vibrava)
        val c = Mensagem.Controle(7, 0x8004, 100, -200, 32767, -32767, 123, 456)
        assertEquals(c, Leitor(ByteArrayInputStream(c.codificar())).proxima())

        val a = Mensagem.AmostraMovimento(1_000_000_123L, floatArrayOf(0.5f, -1f, 2f), floatArrayOf(0f, 9.8f, -0.1f))
        val bytesMov = Mensagem.Movimento(listOf(a, a)).codificar()
        assertEquals(8 + 8 + 2 * 32, bytesMov.size)
        val mov = assertIs<Mensagem.Movimento>(Leitor(ByteArrayInputStream(bytesMov)).proxima())
        assertEquals(2, mov.amostras.size)
        assertEquals(1_000_000_123L, mov.amostras[1].instanteNs)
        assertContentEquals(a.giro, mov.amostras[0].giro)
        assertContentEquals(a.acel, mov.amostras[1].acel)

        // como o PS5 monta: u8 bits, u8[3], u8 padrão[15]; o bit 0 é o bit baixo do primeiro byte
        val corpo = ByteArray(20).also { it[0] = 32; it[4] = 0x0F; it[7] = 0x80.toByte() }
        val v = assertIs<Mensagem.Vibrar>(Leitor(ByteArrayInputStream(mensagem(12, 0, corpo))).proxima())
        assertEquals(32, v.bits)
        assertTrue(v.ligado(0) && v.ligado(3) && !v.ligado(4) && v.ligado(31) && !v.ligado(30))

        // quem pede chave marca o bit 8 do campo codecs do OLA (o PS5 só usa a Venc sem chave periódica com ele)
        val ola = Mensagem.Ola(2340, 1080, "S25", codecs = Protocolo.bitCodec(Protocolo.CODEC_H265) or Protocolo.OLA_PEDE_CHAVE)
        assertEquals("0201", ola.codificar().copyOfRange(8 + 6, 8 + 8).hex())

        assertEquals("0d00000000000000", Mensagem.PedirChave.codificar().hex())
        assertEquals(Mensagem.PedirChave, Leitor(ByteArrayInputStream(Mensagem.PedirChave.codificar())).proxima())
    }

    @Test fun tchauEstadoPingPong() {
        val tchau = mensagem(8, 0, le(8).put(3).put(0).put(0).put(0).putInt(0x80020001.toInt()).array())
        val m = assertIs<Mensagem.Tchau>(Leitor(ByteArrayInputStream(tchau)).proxima())
        assertEquals(Motivo.ENCODER_RETOMADO, m.motivo)
        assertEquals(0x80020001L, m.erro)
        assertContentEquals(tchau, m.codificar())
        assertEquals("08000000080000000600000000000000", Mensagem.Tchau(Motivo.APARELHO_SAIU).codificar().hex())

        val estado = mensagem(5, 0, le(8).put(5).put(0).put(0).put(0).putInt(7).array())
        assertEquals(Mensagem.Estado(EstadoConsole.SEM_ENCODER, 7), Leitor(ByteArrayInputStream(estado)).proxima())

        val ping = Mensagem.Ping(0x0102030405060708).codificar()
        assertEquals("06000000080000000807060504030201", ping.hex())
        val pong = Mensagem.Pong(0x0102030405060708).codificar()
        assertEquals("07", pong.hex().take(2))
        assertEquals(Mensagem.Pong(0x0102030405060708), Leitor(ByteArrayInputStream(pong)).proxima())

        for (motivo in 1..6) assertFalse(Motivo.descrever(motivo).contains("motivo"))
    }

    @Test fun tipoDesconhecidoPulado() {
        val futuro = mensagem(42, 7, ByteArray(20000) { it.toByte() })
        val vazio = mensagem(200, 0, ByteArray(0))
        val bytes = futuro + vazio + Mensagem.Ping(5).codificar()
        val leitor = Leitor(Picotado(bytes, 1000))
        assertEquals(Mensagem.Desconhecida(42, 7, 20000), leitor.proxima())
        assertEquals(Mensagem.Desconhecida(200, 0, 0), leitor.proxima())
        assertEquals(Mensagem.Ping(5), leitor.proxima())
        assertNull(leitor.proxima())
        assertEquals(bytes.size.toLong(), leitor.bytesLidos)
    }

    @Test fun leituraFragmentada() {
        val quadro = ByteArray(50_000) { (it * 7).toByte() }
        val fluxo = Mensagem.BemVindo(1, 1, 960, 540, 60, "Jogo").codificar() +
            Mensagem.Estado(EstadoConsole.TRANSMITINDO, 0).codificar() +
            Mensagem.Video(1, 1000, true, quadro).codificar() +
            mensagem(99, 0, ByteArray(3)) +
            Mensagem.Video(2, 17666, false, quadro.copyOf(10)).codificar() +
            Mensagem.Tchau(Motivo.JOGO_DESLIGOU).codificar()
        for (pedaco in listOf(1, 3, 7, 8, 9, 4096)) {
            val l = Leitor(Picotado(fluxo, pedaco))
            assertIs<Mensagem.BemVindo>(l.proxima())
            assertEquals(Mensagem.Estado(3, 0), l.proxima())
            val v1 = assertIs<Mensagem.Video>(l.proxima())
            assertContentEquals(quadro, v1.quadro(), "pedaço $pedaco")
            assertIs<Mensagem.Desconhecida>(l.proxima())
            val v2 = assertIs<Mensagem.Video>(l.proxima())
            assertEquals(2, v2.numero)
            assertFalse(v2.chave)
            assertEquals(Mensagem.Tchau(1, 0), l.proxima())
            assertNull(l.proxima())
        }
    }

    @Test fun conexaoCaiNoMeio() {
        val inteiro = Mensagem.Video(1, 1, true, ByteArray(100)).codificar()
        assertFailsWith<EOFException> { Leitor(ByteArrayInputStream(inteiro.copyOf(50))).proxima() }
        assertFailsWith<EOFException> { Leitor(ByteArrayInputStream(inteiro.copyOf(5))).proxima() }
        assertNull(Leitor(ByteArrayInputStream(ByteArray(0))).proxima())
    }

    @Test fun tamanhoAbsurdoOuCurto() {
        val enorme = le(8).put(3).put(0).putShort(0).putInt(-1).array()
        assertFailsWith<ErroProtocolo> { Leitor(ByteArrayInputStream(enorme)).proxima() }
        assertFailsWith<ErroProtocolo> { Leitor(ByteArrayInputStream(mensagem(3, 1, ByteArray(10)))).proxima() }
        assertFailsWith<ErroProtocolo> { Leitor(ByteArrayInputStream(mensagem(6, 0, ByteArray(4)))).proxima() }
    }

    @Test fun olaLevaOsCodecs() {
        val ola = Mensagem.Ola(2340, 1080, "S25", codecs = Protocolo.bitCodec(Protocolo.CODEC_H264) or Protocolo.bitCodec(Protocolo.CODEC_H265))
        val bytes = ola.codificar()
        assertEquals(3, bytes[8 + 6].toInt())
        assertEquals(ola, Leitor(ByteArrayInputStream(bytes)).proxima())
    }

    @Test fun parametrosDoH265() {
        fun nal(vararg b: Int) = byteArrayOf(0, 0, 0, 1) + b.map { it.toByte() }.toByteArray()
        val vps = nal(0x40, 0x01, 0x0c)
        val sps = nal(0x42, 0x01, 0x01)
        val pps = nal(0x44, 0x01, 0xc1)
        val idr = nal(0x26, 0x01, 0xaf) // IDR_W_RADL (19)
        val quadro = vps + sps + pps + idr
        assertEquals((vps + sps + pps).toList(), AnnexB.parametrosHevc(quadro)!!.toList())
        assertEquals(listOf(32, 33, 34, 19), AnnexB.nals(quadro, hevc = true).map { it.tipo })
        assertNull(AnnexB.parametrosHevc(sps + pps + idr))
    }

    /** Vetores gerados com o struct.pack do Python, do mesmo jeito que o ferramentas/ver-segunda-tela.py. */
    @Test fun vetoresDoPython() {
        assertEquals("010000002c0000000100800738040000000000004d61632028746573746529" + "00".repeat(21),
            Mensagem.Ola(1920, 1080, "Mac (teste)").codificar().hex())
        assertEquals("0401000004000000ff3fffbf", Mensagem.Toque(true, 16383, 49151).codificar().hex())
        val anuncio = ("53544c410100cbc3c0031c020000000057696e642057616b6572204844" + "00".repeat(51))
            .chunked(2).map { it.toInt(16).toByte() }.toByteArray()
        assertEquals(Anuncio(1, 50123, 960, 540, 0, "Wind Waker HD"), Anuncio.ler(anuncio))
    }
}
