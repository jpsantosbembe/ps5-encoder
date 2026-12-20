package dev.bembe.segundatela.protocolo

import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Protocolo da segunda tela, versão 1 (PROTOCOLO.md). Inteiros little-endian em tudo. */
object Protocolo {
    const val VERSAO = 1
    const val PORTA_DESCOBERTA = 9300
    const val MAGICO_ANUNCIO = "STLA"
    const val TAMANHO_ANUNCIO = 80
    const val TAMANHO_CABECALHO = 8
    const val TAMANHO_OLA = 44
    const val TAMANHO_BEMVINDO = 76
    const val CODEC_H264 = 1
    const val CODEC_H265 = 2

    /** O bit de [codec] no campo codecs do OLA (bit 0 = H.264, bit 1 = H.265). */
    fun bitCodec(codec: Int) = 1 shl (codec - 1)

    /**
     * No campo codecs do OLA: o aparelho manda PEDIR_CHAVE quando perde a sequência. Só com ele o PS5 usa o modo de
     * baixa latência da Venc, que não tem quadro-chave periódico.
     */
    const val OLA_PEDE_CHAVE = 0x100

    /** Cabeçalho do VIDEO antes do quadro: número, reservado, instante em µs. */
    const val CABECALHO_VIDEO = 16

    /** Cabeçalho do AUDIO antes das amostras: número do bloco, amostras por canal, instante em µs. */
    const val CABECALHO_AUDIO = 16
    /** O AUDIO é sempre PCM s16le estéreo a 48 kHz. */
    const val AUDIO_TAXA = 48_000
    const val AUDIO_CANAIS = 2

    /** Teto de sanidade para o tamanho de uma mensagem (um quadro 1080p cabe com folga). */
    const val TAMANHO_MAXIMO = 16 * 1024 * 1024

    /** Coordenada máxima do toque (0..65535 na imagem). */
    const val TOQUE_MAXIMO = 65535

    const val NOME_OLA = 32
    const val NOME_JOGO = 64
    /** Conteúdo do CONTROLE. */
    const val TAMANHO_CONTROLE = 32
    /** Analógico no CONTROLE: de −[EIXO_MAXIMO] a [EIXO_MAXIMO]. */
    const val EIXO_MAXIMO = 32767
    /** MOVIMENTO: cabeçalho e cada amostra; no máximo [AMOSTRAS_MOVIMENTO] amostras por mensagem. */
    const val CABECALHO_MOVIMENTO = 8
    const val TAMANHO_AMOSTRA = 32
    const val AMOSTRAS_MOVIMENTO = 16
    /** VIBRAR: o padrão do motor do GamePad, até [BITS_VIBRAR] bits de 1/120 s. */
    const val TAMANHO_VIBRAR = 20
    const val BITS_VIBRAR = 120
    const val BIT_VIBRAR_US = 8333
}

/** Botões do CONTROLE: os bits do VPAD do Wii U (os mesmos do GamePad para o jogo). */
object BotaoGamePad {
    const val A = 0x8000
    const val B = 0x4000
    const val X = 0x2000
    const val Y = 0x1000
    const val ESQUERDA = 0x0800
    const val DIREITA = 0x0400
    const val CIMA = 0x0200
    const val BAIXO = 0x0100
    const val ZL = 0x0080
    const val ZR = 0x0040
    const val L = 0x0020
    const val R = 0x0010
    const val MAIS = 0x0008
    const val MENOS = 0x0004
    const val HOME = 0x0002
    const val ANALOGICO_D = 0x00020000
    const val ANALOGICO_E = 0x00040000
}

/** Tipos de mensagem do TCP. */
object Tipo {
    const val OLA = 1
    const val BEMVINDO = 2
    const val VIDEO = 3
    const val TOQUE = 4
    const val ESTADO = 5
    const val PING = 6
    const val PONG = 7
    const val TCHAU = 8
    const val AUDIO = 9
    const val CONTROLE = 10
    const val MOVIMENTO = 11
    const val VIBRAR = 12
    const val PEDIR_CHAVE = 13
}

/** Motivos do TCHAU. */
object Motivo {
    const val JOGO_DESLIGOU = 1
    const val ENCODER_NEGADO = 2
    const val ENCODER_RETOMADO = 3
    const val OUTRO_APARELHO = 4
    const val VERSAO = 5
    const val APARELHO_SAIU = 6

    fun descrever(motivo: Int): String = when (motivo) {
        JOGO_DESLIGOU -> "O jogo desligou a segunda tela"
        ENCODER_NEGADO -> "O PS5 não liberou o encoder de vídeo"
        ENCODER_RETOMADO -> "O PS5 pegou o encoder de volta (Remote Play ou transmissão)"
        OUTRO_APARELHO -> "Outro aparelho já está conectado"
        VERSAO -> "Versão do protocolo não suportada"
        APARELHO_SAIU -> "O aparelho saiu"
        else -> "Desconectado (motivo $motivo)"
    }
}

/** Estados do lado do PS5 (st_estado_t em include/segunda_tela.h). */
object EstadoConsole {
    const val DESLIGADA = 0
    const val ESPERANDO = 1
    const val CONECTANDO = 2
    const val TRANSMITINDO = 3
    const val SEM_REDE = 4
    const val SEM_ENCODER = 5
    const val ENCODER_RETOMADO = 6

    fun descrever(estado: Int): String = when (estado) {
        DESLIGADA -> "Segunda tela desligada no jogo"
        ESPERANDO -> "Esperando o aparelho"
        CONECTANDO -> "Pedindo o encoder ao PS5…"
        TRANSMITINDO -> "Transmitindo"
        SEM_REDE -> "O PS5 está sem rede"
        SEM_ENCODER -> "O PS5 não liberou o encoder de vídeo"
        ENCODER_RETOMADO -> "O PS5 pegou o encoder de volta"
        else -> "Estado $estado"
    }
}

class ErroProtocolo(mensagem: String) : java.io.IOException(mensagem)

/** Pacote UDP com que o PS5 se anuncia na porta 9300. O IP vem da origem do pacote, não daqui. */
data class Anuncio(
    val versao: Int,
    val porta: Int,
    val largura: Int,
    val altura: Int,
    val flags: Int,
    val jogo: String,
) {
    val ocupado: Boolean get() = flags and 1 != 0

    fun codificar(): ByteArray {
        val b = le(Protocolo.TAMANHO_ANUNCIO)
        b.put(Protocolo.MAGICO_ANUNCIO.toByteArray(Charsets.US_ASCII))
        b.putShort(versao.toShort()).putShort(porta.toShort()).putShort(largura.toShort())
            .putShort(altura.toShort()).putShort(flags.toShort()).putShort(0)
        b.put(textoFixo(jogo, Protocolo.NOME_JOGO))
        return b.array()
    }

    companion object {
        /** Lê um pacote de anúncio; null se não for nosso (mágico, versão ou tamanho errados). */
        fun ler(pacote: ByteArray, deslocamento: Int = 0, tamanho: Int = pacote.size - deslocamento): Anuncio? {
            if (tamanho < Protocolo.TAMANHO_ANUNCIO) return null
            val b = ByteBuffer.wrap(pacote, deslocamento, tamanho).order(ByteOrder.LITTLE_ENDIAN)
            for (c in Protocolo.MAGICO_ANUNCIO) if (b.get() != c.code.toByte()) return null
            val versao = b.u16()
            if (versao != Protocolo.VERSAO) return null
            val porta = b.u16()
            if (porta == 0) return null
            val largura = b.u16()
            val altura = b.u16()
            val flags = b.u16()
            b.u16() // reservado
            val jogo = lerTextoFixo(b, Protocolo.NOME_JOGO)
            return Anuncio(versao, porta, largura, altura, flags, jogo)
        }
    }
}

/** Mensagens do TCP, já com o conteúdo interpretado. */
sealed interface Mensagem {
    val tipo: Int
    val flags: Int get() = 0

    /** Primeira mensagem do aparelho. */
    data class Ola(
        val largura: Int,
        val altura: Int,
        val nome: String,
        val codigo: Long = 0,
        val versao: Int = Protocolo.VERSAO,
        /** Os codecs que o aparelho decodifica, um bit cada ([Protocolo.bitCodec]); 0 = só H.264 (apps antigos). */
        val codecs: Int = 0,
    ) : Mensagem {
        override val tipo get() = Tipo.OLA
    }

    data class BemVindo(
        val versao: Int,
        val codec: Int,
        val largura: Int,
        val altura: Int,
        val fps: Int,
        val jogo: String,
        /** 0 = sem som; 1 = o PS5 manda AUDIO (PCM s16le estéreo 48 kHz). */
        val audio: Int = 0,
    ) : Mensagem {
        override val tipo get() = Tipo.BEMVINDO
    }

    /**
     * Um quadro H.264 em Annex B. Para não copiar o quadro, guarda o conteúdo inteiro da mensagem e onde o
     * quadro começa dentro dele.
     */
    class Video(
        val numero: Long,
        val instanteUs: Long,
        val chave: Boolean,
        val buffer: ByteArray,
        val inicio: Int = 0,
        val tamanho: Int = buffer.size - inicio,
    ) : Mensagem {
        override val tipo get() = Tipo.VIDEO
        override val flags get() = if (chave) 1 else 0
        fun quadro(): ByteArray = buffer.copyOfRange(inicio, inicio + tamanho)
    }

    /**
     * Um bloco de som: [amostras] por canal, PCM s16le intercalado (E, D...). Como o VIDEO, guarda o conteúdo inteiro
     * e onde as amostras começam.
     */
    class Audio(
        val numero: Long,
        val amostras: Int,
        val instanteUs: Long,
        val buffer: ByteArray,
        val inicio: Int = 0,
        val tamanho: Int = buffer.size - inicio,
    ) : Mensagem {
        override val tipo get() = Tipo.AUDIO
        fun pcm(): ByteArray = buffer.copyOfRange(inicio, inicio + tamanho)
    }

    /** Toque em 0..65535 na imagem; apertado = false quando o dedo sai. */
    data class Toque(val apertado: Boolean, val x: Int, val y: Int) : Mensagem {
        override val tipo get() = Tipo.TOQUE
        override val flags get() = if (apertado) 1 else 0
    }

    /**
     * O estado do controle do aparelho (o GamePad): [botoes] com os bits de [BotaoGamePad], analógicos de
     * −32767 a 32767 (y positivo para cima). [eventoUs] é o instante do aperto e [envioUs] o da escrita no socket, os dois
     * no relógio do PS5 (0 = relógio ainda não acertado); quem converte é a [Sessao] na escrita.
     */
    data class Controle(
        val numero: Long,
        val botoes: Int,
        val lx: Int,
        val ly: Int,
        val rx: Int,
        val ry: Int,
        val eventoUs: Long,
        val envioUs: Long = 0,
    ) : Mensagem {
        override val tipo get() = Tipo.CONTROLE
    }

    /**
     * Uma amostra dos sensores do aparelho, nos eixos de quem o segura deitado com a tela para si (os do SDL): x para a
     * direita, y para cima, z saindo da tela. [instanteNs] é o relógio dos sensores do aparelho (só as diferenças
     * contam), [giro] em rad/s e [acel] em m/s², com a gravidade (parado e em pé, y ≈ +9,8).
     */
    class AmostraMovimento(val instanteNs: Long, val giro: FloatArray, val acel: FloatArray)

    /** O movimento do aparelho (o giroscópio do GamePad): até [Protocolo.AMOSTRAS_MOVIMENTO] amostras, em ordem. */
    data class Movimento(val amostras: List<AmostraMovimento>) : Mensagem {
        override val tipo get() = Tipo.MOVIMENTO
    }

    /**
     * O motor do GamePad (PS5 → aparelho): [bits] bits de 1/120 s, o bit i em `padrao[i / 8] >> (i % 8) & 1`. Um padrão
     * novo troca o que está tocando; ao fim, para. Zero bits: para já.
     */
    data class Vibrar(val bits: Int, val padrao: ByteArray) : Mensagem {
        override val tipo get() = Tipo.VIBRAR
        fun ligado(i: Int): Boolean = (padrao[i / 8].toInt() shr (i % 8)) and 1 != 0
    }

    /** O aparelho perdeu a sequência do vídeo (decodificador reiniciado, quadros descartados): o próximo quadro sai chave. */
    data object PedirChave : Mensagem {
        override val tipo get() = Tipo.PEDIR_CHAVE
    }

    data class Estado(val estado: Int, val erro: Long) : Mensagem {
        override val tipo get() = Tipo.ESTADO
    }

    data class Ping(val valor: Long) : Mensagem {
        override val tipo get() = Tipo.PING
    }

    data class Pong(val valor: Long) : Mensagem {
        override val tipo get() = Tipo.PONG
    }

    data class Tchau(val motivo: Int, val erro: Long = 0) : Mensagem {
        override val tipo get() = Tipo.TCHAU
    }

    /** Tipo que esta versão não conhece: o conteúdo foi pulado. */
    data class Desconhecida(override val tipo: Int, override val flags: Int, val tamanho: Long) : Mensagem
}

/** Monta a mensagem completa (cabeçalho de 8 bytes + conteúdo). */
fun Mensagem.codificar(): ByteArray {
    val corpo: ByteArray = when (this) {
        is Mensagem.Ola -> le(Protocolo.TAMANHO_OLA).apply {
            putShort(versao.toShort()).putShort(largura.toShort()).putShort(altura.toShort()).putShort(codecs.toShort())
            putInt(codigo.toInt())
            put(textoFixo(nome, Protocolo.NOME_OLA))
        }.array()
        is Mensagem.BemVindo -> le(Protocolo.TAMANHO_BEMVINDO).apply {
            putShort(versao.toShort()).putShort(codec.toShort()).putShort(largura.toShort())
            putShort(altura.toShort()).putShort(fps.toShort()).putShort(audio.toShort())
            put(textoFixo(jogo, Protocolo.NOME_JOGO))
        }.array()
        is Mensagem.Video -> le(Protocolo.CABECALHO_VIDEO + tamanho).apply {
            putInt(numero.toInt()).putInt(0).putLong(instanteUs)
            put(buffer, inicio, tamanho)
        }.array()
        is Mensagem.Audio -> le(Protocolo.CABECALHO_AUDIO + tamanho).apply {
            putInt(numero.toInt()).putInt(amostras).putLong(instanteUs)
            put(buffer, inicio, tamanho)
        }.array()
        is Mensagem.Toque -> le(4).apply {
            putShort(x.coerceIn(0, Protocolo.TOQUE_MAXIMO).toShort())
            putShort(y.coerceIn(0, Protocolo.TOQUE_MAXIMO).toShort())
        }.array()
        is Mensagem.Controle -> le(Protocolo.TAMANHO_CONTROLE).apply {
            putInt(numero.toInt()).putInt(botoes)
            for (v in intArrayOf(lx, ly, rx, ry)) putShort(v.coerceIn(-Protocolo.EIXO_MAXIMO, Protocolo.EIXO_MAXIMO).toShort())
            putLong(eventoUs).putLong(envioUs)
        }.array()
        is Mensagem.Movimento -> {
            require(amostras.size in 1..Protocolo.AMOSTRAS_MOVIMENTO) { "MOVIMENTO com ${amostras.size} amostras" }
            le(Protocolo.CABECALHO_MOVIMENTO + Protocolo.TAMANHO_AMOSTRA * amostras.size).apply {
                putShort(amostras.size.toShort()).putShort(0).putInt(0)
                for (a in amostras) {
                    putLong(a.instanteNs)
                    for (i in 0..2) putFloat(a.giro[i])
                    for (i in 0..2) putFloat(a.acel[i])
                }
            }.array()
        }
        is Mensagem.Vibrar -> le(Protocolo.TAMANHO_VIBRAR).apply {
            put(bits.coerceIn(0, Protocolo.BITS_VIBRAR).toByte()).put(0).put(0).put(0)
            put(padrao, 0, minOf(padrao.size, Protocolo.TAMANHO_VIBRAR - 4))
        }.array()
        Mensagem.PedirChave -> ByteArray(0)
        is Mensagem.Estado -> le(8).apply { put(estado.toByte()).put(0).put(0).put(0).putInt(erro.toInt()) }.array()
        is Mensagem.Ping -> le(8).putLong(valor).array()
        is Mensagem.Pong -> le(8).putLong(valor).array()
        is Mensagem.Tchau -> le(8).apply { put(motivo.toByte()).put(0).put(0).put(0).putInt(erro.toInt()) }.array()
        is Mensagem.Desconhecida -> ByteArray(tamanho.toInt())
    }
    val tudo = le(Protocolo.TAMANHO_CABECALHO + corpo.size)
    tudo.put(tipo.toByte()).put(flags.toByte()).putShort(0).putInt(corpo.size)
    tudo.put(corpo)
    return tudo.array()
}

/** Cabeçalho de 8 bytes já lido. */
data class Cabecalho(val tipo: Int, val flags: Int, val tamanho: Long) {
    companion object {
        fun ler(b: ByteArray, deslocamento: Int = 0): Cabecalho {
            val buf = ByteBuffer.wrap(b, deslocamento, Protocolo.TAMANHO_CABECALHO).order(ByteOrder.LITTLE_ENDIAN)
            val tipo = buf.get().toInt() and 0xff
            val flags = buf.get().toInt() and 0xff
            buf.u16() // reservado
            val tamanho = buf.int.toLong() and 0xffffffffL
            return Cabecalho(tipo, flags, tamanho)
        }
    }
}

/** Interpreta o conteúdo de uma mensagem de tipo conhecido. Tipos desconhecidos viram [Mensagem.Desconhecida]. */
fun decodificar(cab: Cabecalho, corpo: ByteArray): Mensagem {
    val b = ByteBuffer.wrap(corpo).order(ByteOrder.LITTLE_ENDIAN)
    fun exigir(n: Int, nome: String) {
        if (corpo.size < n) throw ErroProtocolo("$nome curto: ${corpo.size} bytes, esperado $n")
    }
    return when (cab.tipo) {
        Tipo.OLA -> {
            exigir(12, "OLA")
            val versao = b.u16()
            val largura = b.u16()
            val altura = b.u16()
            val codecs = b.u16()
            val codigo = b.int.toLong() and 0xffffffffL
            Mensagem.Ola(largura, altura, lerTextoFixo(b, Protocolo.NOME_OLA), codigo, versao, codecs)
        }
        Tipo.BEMVINDO -> {
            exigir(12, "BEMVINDO")
            val versao = b.u16()
            val codec = b.u16()
            val largura = b.u16()
            val altura = b.u16()
            val fps = b.u16()
            val audio = b.u16()
            Mensagem.BemVindo(versao, codec, largura, altura, fps, lerTextoFixo(b, Protocolo.NOME_JOGO), audio)
        }
        Tipo.VIDEO -> {
            exigir(Protocolo.CABECALHO_VIDEO, "VIDEO")
            val numero = b.int.toLong() and 0xffffffffL
            b.int
            val instante = b.long
            Mensagem.Video(numero, instante, cab.flags and 1 != 0, corpo, Protocolo.CABECALHO_VIDEO,
                corpo.size - Protocolo.CABECALHO_VIDEO)
        }
        Tipo.AUDIO -> {
            exigir(Protocolo.CABECALHO_AUDIO, "AUDIO")
            val numero = b.int.toLong() and 0xffffffffL
            val amostras = b.int
            val instante = b.long
            Mensagem.Audio(numero, amostras, instante, corpo, Protocolo.CABECALHO_AUDIO,
                corpo.size - Protocolo.CABECALHO_AUDIO)
        }
        Tipo.TOQUE -> {
            exigir(4, "TOQUE")
            Mensagem.Toque(cab.flags and 1 != 0, b.u16(), b.u16())
        }
        Tipo.ESTADO -> {
            exigir(1, "ESTADO")
            val estado = b.get().toInt() and 0xff
            val erro = if (corpo.size >= 8) b.getInt(4).toLong() and 0xffffffffL else 0
            Mensagem.Estado(estado, erro)
        }
        Tipo.PING -> {
            exigir(8, "PING")
            Mensagem.Ping(b.long)
        }
        Tipo.PONG -> {
            exigir(8, "PONG")
            Mensagem.Pong(b.long)
        }
        Tipo.CONTROLE -> {
            exigir(Protocolo.TAMANHO_CONTROLE, "CONTROLE")
            val numero = b.int.toLong() and 0xffffffffL
            val botoes = b.int
            val lx = b.short.toInt()
            val ly = b.short.toInt()
            val rx = b.short.toInt()
            val ry = b.short.toInt()
            Mensagem.Controle(numero, botoes, lx, ly, rx, ry, b.long, b.long)
        }
        Tipo.MOVIMENTO -> {
            exigir(Protocolo.CABECALHO_MOVIMENTO, "MOVIMENTO")
            val n = b.u16()
            b.position(Protocolo.CABECALHO_MOVIMENTO)
            exigir(Protocolo.CABECALHO_MOVIMENTO + Protocolo.TAMANHO_AMOSTRA * n, "MOVIMENTO")
            Mensagem.Movimento(List(n) {
                val t = b.long
                Mensagem.AmostraMovimento(t, FloatArray(3) { b.float }, FloatArray(3) { b.float })
            })
        }
        Tipo.VIBRAR -> {
            exigir(Protocolo.TAMANHO_VIBRAR, "VIBRAR")
            val bits = minOf(b.get().toInt() and 0xff, Protocolo.BITS_VIBRAR)
            b.position(4)
            Mensagem.Vibrar(bits, ByteArray(Protocolo.TAMANHO_VIBRAR - 4).also { b.get(it) })
        }
        Tipo.PEDIR_CHAVE -> Mensagem.PedirChave
        Tipo.TCHAU -> {
            exigir(1, "TCHAU")
            val motivo = b.get().toInt() and 0xff
            val erro = if (corpo.size >= 8) b.getInt(4).toLong() and 0xffffffffL else 0
            Mensagem.Tchau(motivo, erro)
        }
        else -> Mensagem.Desconhecida(cab.tipo, cab.flags, cab.tamanho)
    }
}

private fun le(n: Int): ByteBuffer = ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN)

private fun ByteBuffer.u16(): Int = short.toInt() and 0xffff

/** Texto UTF-8 em campo fixo de [tamanho] bytes, sempre terminado em zero, cortado sem partir caractere. */
internal fun textoFixo(texto: String, tamanho: Int): ByteArray {
    val saida = ByteArray(tamanho)
    var usado = 0
    var i = 0
    while (i < texto.length) {
        val ponto = texto.codePointAt(i)
        val bytes = String(Character.toChars(ponto)).toByteArray(Charsets.UTF_8)
        if (usado + bytes.size > tamanho - 1) break
        bytes.copyInto(saida, usado)
        usado += bytes.size
        i += Character.charCount(ponto)
    }
    return saida
}

/** Lê um campo de texto fixo (ou o que restar do buffer, se vier mais curto), até o primeiro zero. */
private fun lerTextoFixo(b: ByteBuffer, tamanho: Int): String {
    val n = minOf(tamanho, b.remaining())
    val bytes = ByteArray(n)
    b.get(bytes)
    var fim = bytes.indexOf(0)
    if (fim < 0) fim = n
    return String(bytes, 0, fim, Charsets.UTF_8)
}
