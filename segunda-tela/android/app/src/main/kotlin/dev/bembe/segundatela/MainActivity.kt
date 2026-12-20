package dev.bembe.segundatela

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle

class MainActivity : ComponentActivity() {
    private val modelo by viewModels<SegundaTelaViewModel>()
    private var emFrente by mutableStateOf(false)

    // A partir do Android 17 a rede local é uma permissão de execução (mesmo arranjo do nremoteplay).
    private fun redeLocalPermitida() = Build.VERSION.SDK_INT < 37 ||
        checkSelfPermission(Manifest.permission.ACCESS_LOCAL_NETWORK) == PackageManager.PERMISSION_GRANTED

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        windowManager.maximumWindowMetrics.bounds.let { modelo.tamanhoDaTela(it.width(), it.height()) }
        modelo.permissao(redeLocalPermitida())
        setContent {
            val estado by modelo.ui.collectAsStateWithLifecycle()
            var permitido by remember { mutableStateOf(redeLocalPermitida()) }
            // negada sem o sistema querer explicar de novo = "não perguntar mais": o pedido nem abre o diálogo,
            // então o botão passa a levar às configurações do app
            var negadaDeVez by remember { mutableStateOf(false) }
            val pedir = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
                permitido = it
                negadaDeVez = !it && Build.VERSION.SDK_INT >= 37 &&
                    !shouldShowRequestPermissionRationale(Manifest.permission.ACCESS_LOCAL_NETWORK)
                modelo.permissao(it)
            }
            val frente = emFrente
            LaunchedEffect(frente) {
                if (frente) {
                    permitido = redeLocalPermitida()
                    modelo.permissao(permitido)
                }
            }
            val video = estado.tela == Tela.VIDEO
            LaunchedEffect(video) {
                imersivo(video)
                taxaMaxima(video)
                entregaImediata(video)
            }
            MaterialTheme(colorScheme = coresSegundaTela) {
                var menu by remember { mutableStateOf(false) }
                LaunchedEffect(video) { if (!video) menu = false }
                BackHandler(video) { menu = !menu }
                Surface(color = MaterialTheme.colorScheme.background) {
                    if (video) {
                        TelaVideo(
                            estado = estado,
                            modelo = modelo,
                            menuAberto = menu,
                            fecharMenu = { menu = false },
                        )
                    } else {
                        TelaProcura(
                            estado = estado,
                            permitido = permitido,
                            negadaDeVez = negadaDeVez,
                            pedirPermissao = {
                                if (negadaDeVez) abrirConfiguracoesDoApp()
                                else if (Build.VERSION.SDK_INT >= 37) pedir.launch(Manifest.permission.ACCESS_LOCAL_NETWORK)
                            },
                            modelo = modelo,
                        )
                    }
                }
            }
        }
    }

    /**
     * Com o vídeo na tela, pede ao Android que entregue os eventos do controle na hora: por padrão ele junta os
     * movimentos dos analógicos e os entrega no próximo quadro da tela (até um quadro de atraso a mais no GamePad).
     */
    private fun entregaImediata(ligado: Boolean) {
        window.decorView.requestUnbufferedDispatch(if (ligado) InputDevice.SOURCE_CLASS_JOYSTICK else 0)
    }

    /** O controle pareado no aparelho (GameSir e afins) vai ao PS5 como o GamePad enquanto há uma sessão. */
    override fun dispatchKeyEvent(event: KeyEvent): Boolean =
        modelo.controleTecla(event) || super.dispatchKeyEvent(event)

    override fun dispatchGenericMotionEvent(ev: MotionEvent): Boolean =
        modelo.controleEixos(ev) || super.dispatchGenericMotionEvent(ev)

    private fun abrirConfiguracoesDoApp() {
        val intent = Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null))
        try {
            startActivity(intent)
        } catch (_: Exception) {
            startActivity(Intent(Settings.ACTION_SETTINGS))
        }
    }

    /**
     * Com o vídeo na tela, pede a maior taxa de atualização na mesma resolução. Sem isso o modo adaptativo do S25
     * vê conteúdo de 30 fps e baixa a tela para 30 Hz, o que soma até 33 ms de espera pelo vsync. Ao sair, devolve
     * a escolha ao sistema.
     */
    private fun taxaMaxima(ligado: Boolean) {
        val atributos = window.attributes
        val tela = display
        if (ligado && tela != null) {
            val atual = tela.mode
            val melhor = tela.supportedModes
                .filter { it.physicalWidth == atual.physicalWidth && it.physicalHeight == atual.physicalHeight }
                .maxByOrNull { it.refreshRate } ?: atual
            atributos.preferredDisplayModeId = melhor.modeId
            atributos.preferredRefreshRate = melhor.refreshRate
            Log.i(TAG, "Tela: pedindo ${melhor.refreshRate} Hz (modo ${melhor.modeId}, estava em ${atual.refreshRate} Hz)")
        } else {
            atributos.preferredDisplayModeId = 0
            atributos.preferredRefreshRate = 0f
        }
        window.attributes = atributos
    }

    private fun imersivo(ligado: Boolean) {
        val barras = WindowCompat.getInsetsController(window, window.decorView)
        if (ligado) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            barras.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            barras.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            barras.show(WindowInsetsCompat.Type.systemBars())
            barras.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_DEFAULT
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }

    override fun onStart() {
        super.onStart()
        emFrente = true
        modelo.primeiroPlano(true)
    }

    override fun onStop() {
        emFrente = false
        // recriação da Activity (mudança de configuração) não é ir para segundo plano: a sessão segue no ViewModel
        if (!isChangingConfigurations) modelo.primeiroPlano(false)
        super.onStop()
    }
}
