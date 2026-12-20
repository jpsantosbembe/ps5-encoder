package dev.bembe.segundatela

import android.os.Build
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import dev.bembe.segundatela.protocolo.BotaoGamePad
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Protocolo
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * O controle pareado no aparelho (um GameSir acoplado ao celular, por exemplo) como os botões do GamePad do Wii U.
 * Botões pela posição, como no GamePad: o de baixo é B, o da direita A, o da esquerda Y e o de cima X; L1/R1 = L/R,
 * L2/R2 = ZL/ZR, Start = +, Select = −, o botão do meio = HOME. Cada mudança vira um CONTROLE com o instante do evento
 * no relógio do aparelho (µs, o mesmo CLOCK_MONOTONIC do System.nanoTime); a [Sessao] o passa ao relógio do PS5.
 * Chamado só da thread principal.
 */
class ControleDoAparelho {
    private var teclas = 0      // botões que chegam como tecla
    private var eixosBotoes = 0 // direcional (HAT) e gatilhos que chegam como eixo
    private var lx = 0
    private var ly = 0
    private var rx = 0
    private var ry = 0
    private var numero = 0L
    private var enviado: Mensagem.Controle? = null
    /** O controle que mandou o último botão ou eixo (o motor do GamePad, se ele tiver um, é o dele). */
    @Volatile var dispositivo: InputDevice? = null
        private set

    /**
     * O evento veio de um controle de jogo (e não da tela, do teclado ou do controle remoto)? Vale a fonte do evento: o
     * mesmo aparelho pode ter também touchpad e mouse (o DualShock 4, e o GameSir no modo de PS4), que não são o GamePad
     * (o dedo no touchpad viria como o analógico esquerdo no fim do curso). Tecla de controle que chega como teclado
     * conta se o aparelho é um controle.
     */
    fun ehDoControle(dispositivo: InputDevice?, fonte: Int): Boolean {
        if (fonte and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
            fonte and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK) return true
        val doAparelho = dispositivo?.sources ?: 0
        return fonte and InputDevice.SOURCE_KEYBOARD == InputDevice.SOURCE_KEYBOARD &&
            (doAparelho and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
                doAparelho and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK)
    }

    /** Uma tecla do controle. Devolve o CONTROLE a mandar, ou null se nada mudou. */
    fun tecla(e: KeyEvent): Mensagem.Controle? {
        val bit = BOTOES[e.keyCode] ?: return null
        if (e.repeatCount > 0) return null
        e.device?.let { dispositivo = it }
        teclas = when (e.action) {
            KeyEvent.ACTION_DOWN -> teclas or bit
            KeyEvent.ACTION_UP -> teclas and bit.inv()
            else -> return null
        }
        return mudou(instanteUs(e))
    }

    /** Analógicos, direcional e gatilhos. Devolve o CONTROLE a mandar, ou null se nada mudou. */
    fun eixos(e: MotionEvent): Mensagem.Controle? {
        if (e.actionMasked != MotionEvent.ACTION_MOVE) return null
        val d = e.device
        if (d != null) dispositivo = d
        lx = eixo(e, d, MotionEvent.AXIS_X)
        ly = -eixo(e, d, MotionEvent.AXIS_Y) // no Android para baixo é positivo; no GamePad, para cima
        rx = eixo(e, d, MotionEvent.AXIS_Z)
        ry = -eixo(e, d, MotionEvent.AXIS_RZ)
        var b = 0
        val hx = e.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y)
        if (hx < -0.5f) b = b or BotaoGamePad.ESQUERDA
        if (hx > 0.5f) b = b or BotaoGamePad.DIREITA
        if (hy < -0.5f) b = b or BotaoGamePad.CIMA
        if (hy > 0.5f) b = b or BotaoGamePad.BAIXO
        if (maxOf(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE)) > 0.5f) b = b or BotaoGamePad.ZL
        if (maxOf(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS)) > 0.5f) b = b or BotaoGamePad.ZR
        eixosBotoes = b
        return mudou(instanteUs(e))
    }

    /** Solta tudo (a sessão acabou ou o controle saiu): a próxima sessão começa do zero. */
    fun zerar() {
        dispositivo = null
        teclas = 0
        eixosBotoes = 0
        lx = 0; ly = 0; rx = 0; ry = 0
        enviado = null
    }

    private fun mudou(eventoUs: Long): Mensagem.Controle? {
        val botoes = teclas or eixosBotoes
        val antes = enviado
        if (antes != null && antes.botoes == botoes && antes.lx == lx && antes.ly == ly && antes.rx == rx && antes.ry == ry)
            return null
        val m = Mensagem.Controle(numero++, botoes, lx, ly, rx, ry, eventoUs)
        enviado = m
        return m
    }

    private fun eixo(e: MotionEvent, d: InputDevice?, eixo: Int): Int {
        val v = e.getAxisValue(eixo)
        // o DualShock 4 declara zona 0 e para fora do centro (128 de 0 a 255): um mínimo, para parado ser zero
        val zona = maxOf(d?.getMotionRange(eixo, e.source)?.flat ?: 0f, ZONA_MINIMA)
        if (abs(v) <= zona) return 0
        return (v.coerceIn(-1f, 1f) * Protocolo.EIXO_MAXIMO).roundToInt()
    }

    /** A tecla só tem o instante em ms (uptimeMillis, o mesmo CLOCK_MONOTONIC): até 1 ms a menos na medida. */
    private fun instanteUs(e: KeyEvent) = e.eventTime * 1000

    private fun instanteUs(e: MotionEvent) =
        if (Build.VERSION.SDK_INT >= 34) e.eventTimeNanos / 1000 else e.eventTime * 1000

    companion object {
        /** Zona morta mínima dos analógicos (3%): o jogo tem a dele, esta só tira o desvio do centro. */
        private const val ZONA_MINIMA = 0.03f

        private val BOTOES = mapOf(
            KeyEvent.KEYCODE_BUTTON_A to BotaoGamePad.B,
            KeyEvent.KEYCODE_BUTTON_B to BotaoGamePad.A,
            KeyEvent.KEYCODE_BUTTON_X to BotaoGamePad.Y,
            KeyEvent.KEYCODE_BUTTON_Y to BotaoGamePad.X,
            KeyEvent.KEYCODE_BUTTON_L1 to BotaoGamePad.L,
            KeyEvent.KEYCODE_BUTTON_R1 to BotaoGamePad.R,
            KeyEvent.KEYCODE_BUTTON_L2 to BotaoGamePad.ZL,
            KeyEvent.KEYCODE_BUTTON_R2 to BotaoGamePad.ZR,
            KeyEvent.KEYCODE_BUTTON_START to BotaoGamePad.MAIS,
            KeyEvent.KEYCODE_BUTTON_SELECT to BotaoGamePad.MENOS,
            KeyEvent.KEYCODE_BUTTON_MODE to BotaoGamePad.HOME,
            KeyEvent.KEYCODE_BUTTON_THUMBL to BotaoGamePad.ANALOGICO_E,
            KeyEvent.KEYCODE_BUTTON_THUMBR to BotaoGamePad.ANALOGICO_D,
            KeyEvent.KEYCODE_DPAD_UP to BotaoGamePad.CIMA,
            KeyEvent.KEYCODE_DPAD_DOWN to BotaoGamePad.BAIXO,
            KeyEvent.KEYCODE_DPAD_LEFT to BotaoGamePad.ESQUERDA,
            KeyEvent.KEYCODE_DPAD_RIGHT to BotaoGamePad.DIREITA,
        )
    }
}
