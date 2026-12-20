package dev.bembe.segundatela.protocolo

/** Utilidades para H.264 e H.265 em Annex B (códigos de início 00 00 01 ou 00 00 00 01). */
object AnnexB {
    const val NAL_IDR = 5
    const val NAL_SPS = 7
    const val NAL_PPS = 8
    const val HEVC_VPS = 32
    const val HEVC_SPS = 33
    const val HEVC_PPS = 34

    /** Uma unidade NAL: [inicio] aponta para o código de início, [fim] é exclusivo. */
    data class Nal(val tipo: Int, val inicio: Int, val cabecalho: Int, val fim: Int)

    /** As unidades NAL de [dados] entre [de] e [ate]; [hevc]: o tipo é o do cabeçalho do H.265 (6 bits). */
    fun nals(dados: ByteArray, de: Int = 0, ate: Int = dados.size, hevc: Boolean = false): List<Nal> {
        val inicios = mutableListOf<Pair<Int, Int>>() // (código de início, primeiro byte da NAL)
        var i = de
        while (i + 2 < ate) {
            if (dados[i].toInt() == 0 && dados[i + 1].toInt() == 0 && dados[i + 2].toInt() == 1) {
                val codigo = if (i > de && dados[i - 1].toInt() == 0) i - 1 else i
                inicios += codigo to i + 3
                i += 3
            } else i++
        }
        return inicios.mapIndexedNotNull { k, (codigo, cabecalho) ->
            if (cabecalho >= ate) return@mapIndexedNotNull null
            val fim = if (k + 1 < inicios.size) inicios[k + 1].first else ate
            val b = dados[cabecalho].toInt()
            Nal(if (hevc) (b shr 1) and 0x3f else b and 0x1f, codigo, cabecalho, fim)
        }
    }

    /**
     * SPS e PPS (cada um com o seu código de início) para csd-0 e csd-1 do MediaCodec; null se o quadro não
     * trouxer os dois.
     */
    fun parametros(dados: ByteArray, de: Int = 0, ate: Int = dados.size): Pair<ByteArray, ByteArray>? {
        val lista = nals(dados, de, ate)
        val sps = lista.firstOrNull { it.tipo == NAL_SPS } ?: return null
        val pps = lista.firstOrNull { it.tipo == NAL_PPS } ?: return null
        return dados.copyOfRange(sps.inicio, sps.fim) to dados.copyOfRange(pps.inicio, pps.fim)
    }

    /** VPS, SPS e PPS do H.265, juntos e cada um com o seu código de início (o csd-0 do MediaCodec); null se faltar um. */
    fun parametrosHevc(dados: ByteArray, de: Int = 0, ate: Int = dados.size): ByteArray? {
        val lista = nals(dados, de, ate, hevc = true)
        val partes = listOf(HEVC_VPS, HEVC_SPS, HEVC_PPS).map { t -> lista.firstOrNull { it.tipo == t } ?: return null }
        return partes.fold(ByteArray(0)) { acc, n -> acc + dados.copyOfRange(n.inicio, n.fim) }
    }
}
