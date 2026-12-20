package dev.bembe.segundatela.protocolo

import org.junit.Assume.assumeTrue
import java.io.File
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetSocketAddress
import java.net.Socket
import java.util.concurrent.TimeUnit
import kotlin.test.*

/**
 * Tráfego de verdade: sobe o ferramentas/ps5-falso.py no Mac (que manda H.264 gravado do encoder do PS5), acha ele
 * pelo anúncio UDP 9300 e faz uma sessão completa com o mesmo código do app. Só roda com SEGUNDA_TELA_PS5_FALSO=1,
 * porque abre portas na máquina:
 *   SEGUNDA_TELA_PS5_FALSO=1 ./macos27 :protocolo:test --tests '*Ps5FalsoTest*'
 */
class Ps5FalsoTest {
    @Test fun sessaoCompletaComOPs5Falso() {
        assumeTrue(System.getenv("SEGUNDA_TELA_PS5_FALSO") == "1")
        val script = File(System.getProperty("user.dir"), "../../ferramentas/ps5-falso.py").canonicalFile
        assumeTrue(script.isFile)

        val udp = DatagramSocket(null).apply {
            reuseAddress = true
            broadcast = true
            soTimeout = 5000
            bind(InetSocketAddress(Protocolo.PORTA_DESCOBERTA))
        }
        val processo = ProcessBuilder("python3", script.path, "--uma-vez", "--jogo", "Jogo de teste ação")
            .redirectErrorStream(true).redirectOutput(File(System.getProperty("java.io.tmpdir"), "ps5-falso.log"))
            .start()
        try {
            // descoberta
            val buffer = ByteArray(512)
            var achado: Pair<String, Anuncio>? = null
            val limite = System.currentTimeMillis() + 10_000
            while (achado == null && System.currentTimeMillis() < limite) {
                val p = DatagramPacket(buffer, buffer.size)
                udp.receive(p)
                Anuncio.ler(buffer, 0, p.length)?.let { achado = p.address.hostAddress to it }
            }
            val (ip, anuncio) = assertNotNull(achado, "nenhum anúncio em 10 s")
            assertEquals("Jogo de teste ação", anuncio.jogo)
            assertFalse(anuncio.ocupado)
            println("anúncio de $ip: $anuncio")

            Socket(ip, anuncio.porta).use { s ->
                s.tcpNoDelay = true
                s.soTimeout = 5000
                val saida = s.getOutputStream()
                saida.write(Mensagem.Ola(2340, 1080, "Teste JVM").codificar())
                val leitor = Leitor(s.getInputStream().buffered())
                val bv = assertIs<Mensagem.BemVindo>(leitor.proxima())
                assertEquals(Protocolo.CODEC_H264, bv.codec)
                assertEquals("Jogo de teste ação", bv.jogo)
                println("BEMVINDO: $bv")

                var videos = 0
                var chaves = 0
                var pong: Mensagem.Pong? = null
                saida.write(Mensagem.Ping(424242).codificar())
                saida.write(Mensagem.Toque(true, 1000, 2000).codificar())
                saida.write(Mensagem.Toque(false, 1000, 2000).codificar())
                while (videos < 120 || pong == null) {
                    when (val m = leitor.proxima()) {
                        is Mensagem.Video -> {
                            if (videos == 0) {
                                assertTrue(m.chave, "primeiro VIDEO é chave")
                                val (sps, pps) = assertNotNull(AnnexB.parametros(m.buffer, m.inicio, m.inicio + m.tamanho))
                                assertEquals(AnnexB.NAL_SPS, sps[4].toInt() and 0x1f)
                                assertEquals(AnnexB.NAL_PPS, pps[4].toInt() and 0x1f)
                                assertTrue(AnnexB.nals(m.buffer, m.inicio, m.inicio + m.tamanho).any { it.tipo == AnnexB.NAL_IDR })
                            }
                            if (m.chave) chaves++
                            videos++
                        }
                        is Mensagem.Pong -> pong = m
                        null -> fail("o PS5 falso fechou")
                        else -> {}
                    }
                }
                assertEquals(Mensagem.Pong(424242), pong)
                println("$videos quadros, $chaves chaves, ${leitor.bytesLidos} bytes")
                saida.write(Mensagem.Tchau(Motivo.APARELHO_SAIU).codificar())
            }
            assertTrue(processo.waitFor(10, TimeUnit.SECONDS), "o PS5 falso não terminou depois do TCHAU")
            val log = File(System.getProperty("java.io.tmpdir"), "ps5-falso.log").readText()
            println(log)
            assertTrue("toque x=0.015 y=0.031 apertado" in log, "o PS5 falso não viu o toque")
            assertTrue("motivo 6" in log)
        } finally {
            udp.close()
            processo.destroy()
        }
    }
}
