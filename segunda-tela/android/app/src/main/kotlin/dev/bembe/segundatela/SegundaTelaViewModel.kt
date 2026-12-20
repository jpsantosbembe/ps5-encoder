package dev.bembe.segundatela

import android.app.Application
import android.content.Context
import android.net.wifi.WifiManager
import android.os.Build
import android.os.SystemClock
import android.provider.Settings
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import androidx.core.content.edit
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import dev.bembe.segundatela.protocolo.Anuncio
import dev.bembe.segundatela.protocolo.EstadoConsole
import dev.bembe.segundatela.protocolo.GeradorToque
import dev.bembe.segundatela.protocolo.Mensagem
import dev.bembe.segundatela.protocolo.Motivo
import dev.bembe.segundatela.protocolo.Protocolo
import dev.bembe.segundatela.protocolo.Retangulo
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

/** Um jogo que se anunciou na rede. */
data class ConsoleAchado(val ip: String, val anuncio: Anuncio, val vistoMs: Long) {
    val chave get() = "$ip|${anuncio.jogo}"
}

/** O último console usado: reconecta sozinho quando o mesmo IP e jogo voltam a se anunciar. */
data class Lembrado(val ip: String, val jogo: String)

enum class Tela { PROCURA, VIDEO }

data class EstadoUi(
    val tela: Tela = Tela.PROCURA,
    val consoles: List<ConsoleAchado> = emptyList(),
    val problemaProcura: String? = null,
    /** Motivo da última desconexão, mostrado na procura. */
    val aviso: String? = null,
    val alvo: Alvo? = null,
    /** Texto sobre o vídeo enquanto não há imagem (ou quando o PS5 avisa um estado ruim). */
    val fase: String? = null,
    val larguraVideo: Int = 0,
    val alturaVideo: Int = 0,
    val jogo: String? = null,
    val temImagem: Boolean = false,
    val medidas: Medidas? = null,
    val mostrarMedidas: Boolean = false,
    /** Último resumo do atraso (a cada 2 s) e se o indicador do canto aparece. */
    val atraso: ResumoAtraso? = null,
    val mostrarAtraso: Boolean = false,
    val lembrado: Lembrado? = null,
    val reconectarSozinho: Boolean = true,
    /** Reconexão automática esperando o console reaparecer (ou o fim da espera entre tentativas). */
    val aguardandoReconexao: Boolean = false,
    val enderecoManual: String = "",
)

class SegundaTelaViewModel(app: Application) : AndroidViewModel(app) {
    private val prefs = app.getSharedPreferences("segunda_tela", Context.MODE_PRIVATE)
    private val descoberta = Descoberta(app)
    private val _ui = MutableStateFlow(
        EstadoUi(
            lembrado = prefs.getString("ip", null)?.let { ip -> prefs.getString("jogo", null)?.let { Lembrado(ip, it) } },
            reconectarSozinho = prefs.getBoolean("reconectar", true),
            mostrarMedidas = prefs.getBoolean("medidas", false),
            mostrarAtraso = prefs.getBoolean("atraso", false),
            enderecoManual = prefs.getString("manual", "") ?: "",
        )
    )
    val ui: StateFlow<EstadoUi> = _ui.asStateFlow()

    private val achados = LinkedHashMap<String, ConsoleAchado>()
    private var procura: Job? = null
    private var limpeza: Job? = null
    private var repeticao: Job? = null
    private var sessao: Sessao? = null
    private var decodificador: Decodificador? = null
    /**
     * Wi-Fi sem economia de energia durante a sessão (WIFI_MODE_FULL_LOW_LATENCY: o sistema só o aplica com o app na
     * frente e a tela ligada, que é quando há sessão). Sem ele, o rádio cochila entre os quadros e o atraso dá picos.
     */
    private val wifiLock: WifiManager.WifiLock? = runCatching {
        (app.applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager)
            .createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "SegundaTela:sessao")
            .apply { setReferenceCounted(false) }
    }.getOrNull()
    private var surface: Surface? = null
    private val toque = GeradorToque()
    private val controle = ControleDoAparelho()
    /** O giroscópio e o motor do GamePad: os do aparelho, durante a sessão. */
    private val sensores = SensoresDoAparelho(app.applicationContext)
    private val motor = MotorDoGamePad(app.applicationContext) { controle.dispositivo }

    private var primeiroPlano = false
    private var permitido = false
    private var larguraTela = 1920
    private var alturaTela = 1080

    /** Arma a reconexão automática: o próximo anúncio do console lembrado (livre) conecta sozinho. */
    private var armado = true
    private var lembradoVisivel = false
    private var proximaTentativaMs = 0L
    private var falhasSeguidas = 0
    private var procuraDesdeMs = 0L
    /** O usuário mandou sair desta sessão (Desconectar/Cancelar): o fim dela não rearma a reconexão. */
    private var saidaPedida = false

    // ---- ciclo de vida (chamado pela Activity, na thread principal) ----

    fun tamanhoDaTela(largura: Int, altura: Int) {
        larguraTela = maxOf(largura, altura)
        alturaTela = minOf(largura, altura)
    }

    fun permissao(concedida: Boolean) {
        permitido = concedida
        atualizarProcura()
    }

    fun primeiroPlano(ativo: Boolean) {
        primeiroPlano = ativo
        if (!ativo && sessao != null) {
            // em segundo plano o PS5 recebe TCHAU e devolve o encoder; volta sozinho quando o app voltar,
            // a não ser que o usuário já tenha pedido para desconectar (o TCHAU dele ainda pode estar saindo)
            if (!saidaPedida) {
                armado = true
                proximaTentativaMs = 0
            }
            encerrarSessao("Pausado: o app foi para segundo plano")
        }
        atualizarProcura()
    }

    private fun atualizarProcura() {
        val deveProcurar = primeiroPlano && permitido && _ui.value.tela == Tela.PROCURA
        if (deveProcurar && procura == null) {
            // o que foi visto antes da pausa já não vale; a lista se refaz em um segundo
            achados.clear()
            publicarAchados()
            procuraDesdeMs = SystemClock.elapsedRealtime()
            procura = descoberta.rodar(viewModelScope, ::anunciou) { problema ->
                _ui.update { it.copy(problemaProcura = problema) }
            }
            limpeza = viewModelScope.launch {
                while (isActive) {
                    delay(1000)
                    expirar()
                }
            }
        } else if (!deveProcurar && procura != null) {
            procura?.cancel()
            limpeza?.cancel()
            procura = null
            limpeza = null
        }
    }

    // ---- descoberta ----

    /** Chamado na thread de IO da descoberta. */
    private fun anunciou(ip: String, anuncio: Anuncio) {
        viewModelScope.launch {
            val agora = SystemClock.elapsedRealtime()
            val achado = ConsoleAchado(ip, anuncio, agora)
            achados[achado.chave] = achado
            publicarAchados()
            val lembrado = _ui.value.lembrado
            if (lembrado != null && ip == lembrado.ip && anuncio.jogo == lembrado.jogo) {
                if (!lembradoVisivel) {
                    // o console voltou a se anunciar: vale reconectar mesmo depois de um "Desconectar"
                    lembradoVisivel = true
                    armado = true
                }
                tentarReconectar(achado)
            }
        }
    }

    private fun tentarReconectar(achado: ConsoleAchado) {
        val ui = _ui.value
        val pode = ui.tela == Tela.PROCURA && ui.reconectarSozinho && armado && !achado.anuncio.ocupado &&
            SystemClock.elapsedRealtime() >= proximaTentativaMs && primeiroPlano && permitido
        if (pode) conectar(Alvo(achado.ip, achado.anuncio.porta, achado.anuncio.jogo))
    }

    private fun expirar() {
        val agora = SystemClock.elapsedRealtime()
        if (achados.values.removeAll { agora - it.vistoMs > 3500 }) publicarAchados()
        val lembrado = _ui.value.lembrado
        // "sumiu" só vale com a procura rodando há tempo bastante para ter ouvido alguns anúncios
        if (lembrado != null && agora - procuraDesdeMs > 3500 &&
            achados.values.none { it.ip == lembrado.ip && it.anuncio.jogo == lembrado.jogo })
            lembradoVisivel = false
        _ui.update { it.copy(aguardandoReconexao = it.reconectarSozinho && armado && it.lembrado != null) }
    }

    private fun publicarAchados() {
        _ui.update { it.copy(consoles = achados.values.sortedBy { c -> c.anuncio.jogo.lowercase() }) }
    }

    // ---- ações da tela de procura ----

    fun escolher(achado: ConsoleAchado) {
        falhasSeguidas = 0
        proximaTentativaMs = 0
        conectar(Alvo(achado.ip, achado.anuncio.porta, achado.anuncio.jogo))
    }

    fun mudarEnderecoManual(texto: String) {
        _ui.update { it.copy(enderecoManual = texto) }
    }

    /** "IP:porta". Devolve o erro para mostrar, ou null se conectou. */
    fun conectarManual(): String? {
        val texto = _ui.value.enderecoManual.trim()
        val separador = texto.lastIndexOf(':')
        if (separador <= 0) return "Digite IP:porta (a porta muda a cada vez que o jogo abre)"
        val ip = texto.substring(0, separador).trim()
        val porta = texto.substring(separador + 1).trim().toIntOrNull()
        if (porta == null || porta !in 1..65535) return "Porta inválida"
        if (!Regex("""\d{1,3}(\.\d{1,3}){3}""").matches(ip) || ip.split('.').any { it.toInt() > 255 })
            return "IP inválido (use o formato 192.168.1.40)"
        prefs.edit { putString("manual", texto) }
        falhasSeguidas = 0
        proximaTentativaMs = 0
        conectar(Alvo(ip, porta, null))
        return null
    }

    fun mudarReconexao(ligada: Boolean) {
        prefs.edit { putBoolean("reconectar", ligada) }
        if (ligada) armado = true
        _ui.update { it.copy(reconectarSozinho = ligada, aguardandoReconexao = ligada && it.lembrado != null) }
    }

    fun esquecerAviso() = _ui.update { it.copy(aviso = null) }

    // ---- sessão ----

    private fun conectar(alvo: Alvo) {
        if (sessao != null) return
        armado = false
        saidaPedida = false
        lateinit var dec: Decodificador
        dec = Decodificador(
            aoPrimeiroQuadro = { viewModelScope.launch { if (decodificador === dec) evento(EventoSessao.PrimeiroQuadro) } },
            aoDesistir = { texto -> viewModelScope.launch { if (decodificador === dec) encerrarSessao(texto) } },
        )
        surface?.let { dec.definirSurface(it) }
        val nome = Settings.Global.getString(getApplication<Application>().contentResolver, Settings.Global.DEVICE_NAME)
            ?: Build.MODEL
        val ola = Mensagem.Ola(larguraTela, alturaTela, nome, codecs = codecsDoAparelho() or Protocolo.OLA_PEDE_CHAVE)
        lateinit var nova: Sessao
        nova = Sessao(alvo, ola, dec) { e ->
            // a vibração toca já, na thread da rede; o resto passa pela thread principal
            if (e is EventoSessao.Vibrar) motor.tocar(e.mensagem)
            else viewModelScope.launch { if (sessao === nova) evento(e) }
        }
        sessao = nova
        sensores.ligar(nova::enviarMovimento)
        decodificador = dec
        runCatching { wifiLock?.acquire() }
        _ui.update {
            it.copy(tela = Tela.VIDEO, alvo = alvo, aviso = null, temImagem = false, medidas = null, atraso = null,
                jogo = alvo.jogo, larguraVideo = 0, alturaVideo = 0,
                fase = "Conectando a ${alvo.ip}:${alvo.porta}…")
        }
        atualizarProcura()
        nova.iniciar(viewModelScope)
        repeticao = viewModelScope.launch {
            while (isActive) {
                delay(25)
                toque.repetir(SystemClock.uptimeMillis())?.let { nova.enviar(it) }
            }
        }
    }

    private fun evento(e: EventoSessao) {
        when (e) {
            is EventoSessao.BemVindo -> {
                val m = e.mensagem
                val alvo = _ui.value.alvo
                if (alvo != null) {
                    prefs.edit { putString("ip", alvo.ip); putString("jogo", m.jogo) }
                    lembradoVisivel = true
                }
                _ui.update {
                    it.copy(larguraVideo = m.largura, alturaVideo = m.altura, jogo = m.jogo,
                        lembrado = alvo?.let { a -> Lembrado(a.ip, m.jogo) } ?: it.lembrado,
                        fase = if (it.temImagem) null else "Aguardando o primeiro quadro…")
                }
            }
            is EventoSessao.Estado -> _ui.update {
                when (e.estado) {
                    EstadoConsole.TRANSMITINDO, EstadoConsole.ESPERANDO -> if (it.temImagem) it.copy(fase = null) else it
                    else -> it.copy(fase = EstadoConsole.descrever(e.estado) +
                        if (e.erro != 0L) " (erro 0x%08x)".format(e.erro) else "")
                }
            }
            EventoSessao.PrimeiroQuadro -> {
                falhasSeguidas = 0
                _ui.update { it.copy(temImagem = true, fase = null) }
            }
            is EventoSessao.Numeros -> _ui.update { it.copy(medidas = e.medidas) }
            is EventoSessao.Atraso -> _ui.update { it.copy(atraso = e.resumo) }
            is EventoSessao.Fim -> fimDaSessao(e)
            is EventoSessao.Vibrar -> Unit // tocada na thread da rede, na criação da sessão
        }
    }

    private fun fimDaSessao(e: EventoSessao.Fim) {
        if (sessao == null) return
        sessao = null
        repeticao?.cancel()
        repeticao = null
        toque.subir(SystemClock.uptimeMillis())
        controle.zerar()
        sensores.desligar()
        motor.parar()
        // stop/release do codec pode levar até 1 s: fora da thread principal (o próximo decodificador espera este)
        decodificador?.let { d -> Thread { d.close() }.apply { name = "ST-FechaVideo" }.start() }
        decodificador = null
        runCatching { if (wifiLock?.isHeld == true) wifiLock.release() }
        if (e.incompativel) {
            // versão ou codec que um dos lados não conhece: tentar de novo só repete o erro
            armado = false
        } else if (!e.voluntario && !saidaPedida) {
            // queda (inclusive a que o vigia viu) ou TCHAU do PS5: tenta de novo quando o console se anunciar,
            // com espera crescente
            armado = true
            if (!e.viuVideo) falhasSeguidas++
            var espera = if (falhasSeguidas == 0) 1000L else minOf(30_000L, 1500L shl minOf(falhasSeguidas, 5))
            // depois de negar ou pegar o encoder o PS5 recusa (TCHAU 2) por 10 a 60 s: antes disso é tentativa perdida
            if (e.motivoTchau == Motivo.ENCODER_NEGADO || e.motivoTchau == Motivo.ENCODER_RETOMADO)
                espera = maxOf(espera, 10_000L)
            proximaTentativaMs = SystemClock.elapsedRealtime() + espera
        }
        _ui.update {
            it.copy(tela = Tela.PROCURA, aviso = e.texto, fase = null, temImagem = false, medidas = null, atraso = null,
                aguardandoReconexao = it.reconectarSozinho && armado && it.lembrado != null)
        }
        atualizarProcura()
    }

    private fun encerrarSessao(texto: String) {
        sessao?.encerrar(texto)
    }

    /** Botão Desconectar: sai e não reconecta até o console sumir e voltar (ou o usuário escolher de novo). */
    fun desconectar() {
        armado = false
        if (sessao != null) saidaPedida = true
        encerrarSessao("Você desconectou")
    }

    fun alternarMedidas() {
        val novo = !_ui.value.mostrarMedidas
        prefs.edit { putBoolean("medidas", novo) }
        _ui.update { it.copy(mostrarMedidas = novo) }
    }

    fun alternarAtraso() {
        val novo = !_ui.value.mostrarAtraso
        prefs.edit { putBoolean("atraso", novo) }
        _ui.update { it.copy(mostrarAtraso = novo) }
    }

    // ---- vídeo e toque (thread principal) ----

    fun surface(nova: Surface?) {
        surface = nova
        decodificador?.definirSurface(nova)
    }

    fun toqueDescer(x: Float, y: Float, video: Retangulo) {
        toque.descer(x, y, video, SystemClock.uptimeMillis())?.let { sessao?.enviar(it) }
    }

    fun toqueMover(x: Float, y: Float, video: Retangulo) {
        toque.mover(x, y, video, SystemClock.uptimeMillis())?.let { sessao?.enviar(it) }
    }

    fun toqueSubir() {
        toque.subir(SystemClock.uptimeMillis())?.let { sessao?.enviar(it) }
    }

    // ---- o controle pareado no aparelho (thread principal) ----

    /**
     * Uma tecla de controle de jogo: com uma sessão aberta vai ao PS5 (CONTROLE) e não chega à interface; sem sessão,
     * segue para a interface (navegar na tela de procura).
     */
    fun controleTecla(e: KeyEvent): Boolean {
        if (!controle.ehDoControle(e.device, e.source)) return false
        val s = sessao ?: return false
        controle.tecla(e)?.let { s.enviar(it) }
        return true
    }

    /** Analógicos, direcional e gatilhos de um controle de jogo; mesma regra de [controleTecla]. */
    fun controleEixos(e: MotionEvent): Boolean {
        if (!controle.ehDoControle(e.device, e.source)) return false
        val s = sessao ?: return false
        controle.eixos(e)?.let { s.enviar(it) }
        return true
    }

    override fun onCleared() {
        sensores.desligar()
        motor.parar()
        sessao?.encerrar("App fechado")
        decodificador?.close()
        runCatching { if (wifiLock?.isHeld == true) wifiLock.release() }
        super.onCleared()
    }
}
