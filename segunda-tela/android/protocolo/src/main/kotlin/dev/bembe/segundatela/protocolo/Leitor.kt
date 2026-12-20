package dev.bembe.segundatela.protocolo

import java.io.EOFException
import java.io.InputStream

/**
 * Lê mensagens de um fluxo TCP. Aguenta leitura fragmentada (o `read` pode devolver qualquer pedaço) e pula o
 * conteúdo de tipos desconhecidos sem guardá-lo.
 */
class Leitor(private val entrada: InputStream, private val maximo: Int = Protocolo.TAMANHO_MAXIMO) {
    private val cabecalho = ByteArray(Protocolo.TAMANHO_CABECALHO)
    private val descarte = ByteArray(8192)

    /** Bytes lidos desde o início (cabeçalhos incluídos), para medir a taxa. */
    var bytesLidos: Long = 0
        private set

    /**
     * A próxima mensagem; null se o outro lado fechou entre duas mensagens. Fechar no meio de uma mensagem
     * lança [EOFException]; tamanho absurdo lança [ErroProtocolo].
     */
    fun proxima(): Mensagem? {
        if (!lerTudo(cabecalho, 0, cabecalho.size, inicioDeMensagem = true)) return null
        val cab = Cabecalho.ler(cabecalho)
        if (!conhecido(cab.tipo)) {
            pular(cab.tamanho)
            return Mensagem.Desconhecida(cab.tipo, cab.flags, cab.tamanho)
        }
        if (cab.tamanho > maximo) throw ErroProtocolo("mensagem de ${cab.tamanho} bytes (tipo ${cab.tipo})")
        val corpo = ByteArray(cab.tamanho.toInt())
        lerTudo(corpo, 0, corpo.size, inicioDeMensagem = false)
        return decodificar(cab, corpo)
    }

    private fun conhecido(tipo: Int) = tipo in Tipo.OLA..Tipo.PEDIR_CHAVE

    /** Devolve false só se o fluxo acabou antes do primeiro byte de uma mensagem. */
    private fun lerTudo(destino: ByteArray, deslocamento: Int, tamanho: Int, inicioDeMensagem: Boolean): Boolean {
        var feito = 0
        while (feito < tamanho) {
            val n = entrada.read(destino, deslocamento + feito, tamanho - feito)
            if (n < 0) {
                if (feito == 0 && inicioDeMensagem) return false
                throw EOFException("conexão fechada no meio de uma mensagem")
            }
            feito += n
            bytesLidos += n
        }
        return true
    }

    private fun pular(tamanho: Long) {
        var falta = tamanho
        while (falta > 0) {
            val n = entrada.read(descarte, 0, minOf(falta, descarte.size.toLong()).toInt())
            if (n < 0) throw EOFException("conexão fechada no meio de uma mensagem")
            falta -= n
            bytesLidos += n
        }
    }
}
