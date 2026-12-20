package dev.bembe.segundatela

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.display.DisplayManager
import android.os.CombinedVibration
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.util.Log
import android.view.Display
import android.view.InputDevice
import android.view.Surface
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Protocolo


/**
 * O giroscópio do GamePad: o giroscópio e o acelerômetro do aparelho, a [PERIODO_US], passados para os eixos de quem
 * o segura deitado com a tela para si (x para a direita, y para cima, z saindo da tela: os do SDL, que o PS5 espera).
 * Cada amostra do giroscópio sai com o último acelerômetro. Os sensores rodam numa thread própria, ligados só durante
 * uma sessão.
 */
class SensoresDoAparelho(context: Context) {
    private val sensores = context.getSystemService(SensorManager::class.java)
    private val telas = context.getSystemService(DisplayManager::class.java)
    private val giroscopio: Sensor? = sensores?.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
    private val acelerometro: Sensor? = sensores?.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private var thread: HandlerThread? = null
    @Volatile private var destino: ((Mensagem.AmostraMovimento) -> Unit)? = null
    @Volatile private var rotacao = Surface.ROTATION_90
    private val acel = FloatArray(3)
    private var temAcel = false

    private val ouvinteTela = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(id: Int) = Unit
        override fun onDisplayRemoved(id: Int) = Unit
        override fun onDisplayChanged(id: Int) {
            if (id == Display.DEFAULT_DISPLAY) lerRotacao()
        }
    }

    private val ouvinte = object : SensorEventListener {
        override fun onSensorChanged(e: SensorEvent) {
            when (e.sensor.type) {
                Sensor.TYPE_ACCELEROMETER -> {
                    paraATela(e.values, acel)
                    temAcel = true
                }
                Sensor.TYPE_GYROSCOPE -> {
                    if (!temAcel) return // sem a gravidade ainda: o PS5 não saberia para onde é "para cima"
                    val giro = FloatArray(3)
                    paraATela(e.values, giro)
                    destino?.invoke(Mensagem.AmostraMovimento(e.timestamp, giro, acel.copyOf()))
                }
            }
        }

        override fun onAccuracyChanged(s: Sensor?, precisao: Int) = Unit
    }

    /** Liga os sensores; cada amostra vai para [para] (na thread dos sensores). Sem giroscópio, não faz nada. */
    fun ligar(para: (Mensagem.AmostraMovimento) -> Unit) {
        desligar()
        val s = sensores ?: return
        val g = giroscopio
        val a = acelerometro
        if (g == null || a == null) {
            Log.i(TAG, "Sem giroscópio ou acelerômetro: o GamePad fica sem movimento")
            return
        }
        val t = HandlerThread("ST-Sensores", Process.THREAD_PRIORITY_DISPLAY).apply { start() }
        val h = Handler(t.looper)
        thread = t
        destino = para
        temAcel = false
        lerRotacao()
        telas?.registerDisplayListener(ouvinteTela, h)
        s.registerListener(ouvinte, a, PERIODO_US, 0, h)
        s.registerListener(ouvinte, g, PERIODO_US, 0, h)
    }

    fun desligar() {
        val t = thread ?: return
        sensores?.unregisterListener(ouvinte)
        telas?.unregisterDisplayListener(ouvinteTela)
        destino = null
        t.quitSafely()
        thread = null
    }

    private fun lerRotacao() {
        telas?.getDisplay(Display.DEFAULT_DISPLAY)?.let { rotacao = it.rotation }
    }

    /** Dos eixos do aparelho (em pé, na orientação natural) para os da tela como está girada agora. */
    private fun paraATela(v: FloatArray, saida: FloatArray) {
        val x = v[0]
        val y = v[1]
        when (rotacao) {
            Surface.ROTATION_90 -> { saida[0] = -y; saida[1] = x }
            Surface.ROTATION_180 -> { saida[0] = -x; saida[1] = -y }
            Surface.ROTATION_270 -> { saida[0] = y; saida[1] = -x }
            else -> { saida[0] = x; saida[1] = y }
        }
        saida[2] = v[2]
    }

    private companion object {
        /** 200 Hz: o teto sem a permissão de taxa alta; o jogo lê a 30 Hz, mas a integração do giro gosta de mais. */
        const val PERIODO_US = 5000
    }
}

/**
 * O motor do GamePad: o do controle em uso, se ele tiver motor que o Android enxergue (o GameSir no modo de PS4, um
 * DualShock 4, um DualSense), senão o vibrador do aparelho. O padrão do jogo liga e desliga o motor a cada 1/120 s; um
 * motor de verdade não acompanha isso, ele gira mais fraco. Então o padrão vira intensidade, em janelas de [JANELA]
 * bits (1 de 4 ligado = 25%), como o port faz para o DualSense (rumble.h).
 */
class MotorDoGamePad(context: Context, private val controle: () -> InputDevice?) {
    private val doAparelho: Vibrator? =
        context.getSystemService(VibratorManager::class.java)?.defaultVibrator?.takeIf { it.hasVibrator() }
    /** Onde tocou por último: ao trocar de motor, o outro para. */
    @Volatile private var ultimo: Any? = null
    @Volatile private var avisado: Any? = null

    /** Toca o padrão (troca o que estiver tocando). Pode ser chamado de qualquer thread. */
    fun tocar(m: Mensagem.Vibrar) {
        // um controle que desligou continua guardado até o próximo evento de outro: só vale se o sistema ainda o tem
        val dispositivo = controle()?.takeIf { InputDevice.getDevice(it.id) != null }
        val motores = dispositivo?.vibratorManager?.takeIf { it.vibratorIds.isNotEmpty() }
        val alvo: Any = motores ?: doAparelho ?: return
        if (alvo !== avisado) {
            avisado = alvo
            Log.i(TAG, "Motor do GamePad: " + if (motores != null) "o do controle ${dispositivo.name}" else "o do aparelho")
        }
        val intensidade = if (motores != null) motores.defaultVibrator.hasAmplitudeControl()
        else doAparelho?.hasAmplitudeControl() == true
        val tempos = ArrayList<Long>()
        val forcas = ArrayList<Int>()
        var algum = false
        var inicio = 0
        while (inicio < m.bits) {
            val fim = minOf(inicio + JANELA, m.bits)
            var ligados = 0
            for (i in inicio until fim) if (m.ligado(i)) ligados++
            val parte = ligados.toFloat() / (fim - inicio)
            val forca = when {
                intensidade -> (parte * 255).toInt().coerceIn(0, 255)
                parte >= 0.5f -> 255
                else -> 0
            }
            if (forca > 0) algum = true
            val ms = msDoBit(fim) - msDoBit(inicio)
            if (forcas.isNotEmpty() && forcas.last() == forca) {
                tempos[tempos.size - 1] = tempos.last() + ms
            } else if (ms > 0) {
                tempos.add(ms)
                forcas.add(forca)
            }
            inicio = fim
        }
        val antes = ultimo
        if (antes != null && antes !== alvo) parar(antes)
        ultimo = alvo
        if (!algum) {
            parar(alvo)
            return
        }
        // sem controle de intensidade, a forma de onda só aceita 0 e "padrão"
        val amplitudes = forcas.map { if (intensidade || it == 0) it else VibrationEffect.DEFAULT_AMPLITUDE }
        val efeito = VibrationEffect.createWaveform(tempos.toLongArray(), amplitudes.toIntArray(), -1)
        runCatching {
            // no controle, os motores todos juntos (o DualShock tem dois; o GamePad, um)
            if (alvo is VibratorManager) alvo.vibrate(CombinedVibration.createParallel(efeito))
            else (alvo as Vibrator).vibrate(efeito)
        }.onFailure { Log.w(TAG, "Vibração: $it") }
    }

    fun parar() {
        ultimo?.let { parar(it) }
        doAparelho?.cancel()
    }

    private fun parar(alvo: Any) {
        runCatching { if (alvo is VibratorManager) alvo.cancel() else (alvo as Vibrator).cancel() }
    }

    private fun msDoBit(i: Int): Long = (i.toLong() * Protocolo.BIT_VIBRAR_US + 500) / 1000

    private companion object {
        /** 4 bits = 33 ms: o tempo de um motor de vibração responder, mais ou menos. */
        const val JANELA = 4
    }
}
