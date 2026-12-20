package dev.bembe.segundatela

import android.os.SystemClock
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import dev.bembe.segundatela.protocolo.Retangulo

/** Tempo com dois dedos parados para ligar ou desligar a sobreposição de números. */
private const val TOQUE_LONGO_MS = 600L

@Composable
internal fun TelaVideo(
    estado: EstadoUi,
    modelo: SegundaTelaViewModel,
    menuAberto: Boolean,
    fecharMenu: () -> Unit,
) {
    val largura = estado.larguraVideo.takeIf { it > 0 } ?: 16
    val altura = estado.alturaVideo.takeIf { it > 0 } ?: 9
    BoxWithConstraints(Modifier.fillMaxSize().background(Color.Black), contentAlignment = Alignment.Center) {
        val densidade = LocalDensity.current
        val video = with(densidade) {
            Retangulo.encaixar(maxWidth.toPx(), maxHeight.toPx(), estado.larguraVideo, estado.alturaVideo)
        }
        AndroidView(
            factory = { contexto ->
                SurfaceView(contexto).apply {
                    isFocusable = false
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(holder: SurfaceHolder) = modelo.surface(holder.surface)
                        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit
                        override fun surfaceDestroyed(holder: SurfaceHolder) = modelo.surface(null)
                    })
                }
            },
            modifier = Modifier.aspectRatio(largura.toFloat() / altura),
        )
        // camada de toque por cima da SurfaceView, do tamanho da tela inteira (o vídeo é calculado dentro)
        // antes do primeiro quadro (o "Aguardando" opaco por cima) e com o menu aberto, o toque não vai para o jogo
        CamadaDeToque(video, aceitar = estado.temImagem && !menuAberto, modelo, Modifier.fillMaxSize())

        if (!estado.temImagem || estado.fase != null) {
            Aguardando(estado, transparente = estado.temImagem, cancelar = modelo::desconectar)
        }
        if (estado.mostrarMedidas || estado.mostrarAtraso) {
            Column(Modifier.align(Alignment.TopStart).padding(8.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                if (estado.mostrarMedidas) Etiqueta(estado.medidas?.let(::formatarMedidas) ?: "medindo…")
                if (estado.mostrarAtraso) Etiqueta(estado.atraso?.let(::formatarAtraso) ?: "atraso: medindo…")
            }
        }
        if (menuAberto) {
            Menu(estado, modelo, fecharMenu, Modifier.align(Alignment.CenterEnd))
        }
    }
}

@Composable
private fun Etiqueta(texto: String) {
    Text(
        texto,
        Modifier.background(Color.Black.copy(alpha = 0.55f), RoundedCornerShape(6.dp))
            .padding(horizontal = 8.dp, vertical = 3.dp),
        color = Color.White.copy(alpha = 0.85f),
        fontSize = 12.sp,
    )
}

@Composable
private fun CamadaDeToque(video: Retangulo, aceitar: Boolean, modelo: SegundaTelaViewModel, modifier: Modifier) {
    val atual by rememberUpdatedState(video)
    val aceitando by rememberUpdatedState(aceitar)
    Box(modifier.pointerInput(Unit) {
        val margem = 24.dp.toPx()
        awaitEachGesture {
            val primeiro = awaitFirstDown(requireUnconsumed = false)
            if (!aceitando) {
                // sem imagem ainda (ou menu aberto): o gesto inteiro fica deste lado, nada vai para o jogo
                do {
                    val evento = awaitPointerEvent(PointerEventPass.Main)
                } while (evento.changes.any { it.pressed })
                return@awaitEachGesture
            }
            primeiro.consume()
            modelo.toqueDescer(primeiro.position.x, primeiro.position.y, atual)
            // dois dedos: o toque do jogo é solto e o gesto vira o "toque longo com dois dedos"
            var doisDedosDesde = 0L
            var origem = emptyMap<Long, Offset>()
            var alternou = false
            var cancelado = false
            while (true) {
                val espera = if (doisDedosDesde > 0 && !alternou)
                    (doisDedosDesde + TOQUE_LONGO_MS - SystemClock.uptimeMillis()).coerceAtLeast(1) else Long.MAX_VALUE
                val evento = withTimeoutOrNull(espera) { awaitPointerEvent(PointerEventPass.Main) }
                if (evento == null) {
                    // os dois dedos ficaram parados o bastante
                    if (doisDedosDesde > 0 && !alternou) {
                        alternou = true
                        modelo.alternarMedidas()
                    }
                    continue
                }
                val apertados = evento.changes.filter { it.pressed }
                if (apertados.size >= 2 && !cancelado) {
                    cancelado = true
                    modelo.toqueSubir()
                    doisDedosDesde = SystemClock.uptimeMillis()
                    origem = apertados.associate { it.id.value to it.position }
                }
                if (cancelado) {
                    val mexeu = apertados.any { c ->
                        origem[c.id.value]?.let { (c.position - it).getDistance() > margem } ?: false
                    }
                    if (apertados.size < 2 || mexeu) doisDedosDesde = 0
                } else {
                    val dedo = evento.changes.firstOrNull { it.id == primeiro.id }
                    if (dedo == null || !dedo.pressed) {
                        modelo.toqueSubir()
                    } else {
                        modelo.toqueMover(dedo.position.x, dedo.position.y, atual)
                    }
                }
                evento.changes.forEach { it.consume() }
                if (apertados.isEmpty()) break
                if (!cancelado && evento.changes.none { it.id == primeiro.id && it.pressed }) {
                    // o primeiro dedo saiu e sobrou outro: este gesto acabou para o jogo
                    cancelado = true
                }
            }
        }
    })
}

@Composable
private fun Aguardando(estado: EstadoUi, transparente: Boolean, cancelar: () -> Unit) {
    Column(
        Modifier.fillMaxSize().background(if (transparente) Color.Black.copy(alpha = 0.55f) else Color.Black),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(14.dp, Alignment.CenterVertically),
    ) {
        Pontinhos()
        Text(
            estado.fase ?: "Aguardando vídeo…",
            color = Color.White,
            style = MaterialTheme.typography.titleMedium,
            textAlign = TextAlign.Center,
        )
        val origem = listOfNotNull(estado.jogo, estado.alvo?.let { "${it.ip}:${it.porta}" }).joinToString(" · ")
        if (origem.isNotEmpty()) {
            Text(origem, color = Color.White.copy(alpha = 0.6f), style = MaterialTheme.typography.bodySmall)
        }
        if (!transparente) {
            Spacer(Modifier.size(4.dp))
            TextButton(cancelar) { Text("Cancelar") }
        }
    }
}

@Composable
private fun Menu(estado: EstadoUi, modelo: SegundaTelaViewModel, fechar: () -> Unit, modifier: Modifier) {
    Surface(
        modifier.padding(16.dp).width(260.dp),
        shape = MaterialTheme.shapes.extraLarge,
        color = MaterialTheme.colorScheme.surfaceContainer.copy(alpha = 0.94f),
    ) {
        Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Text(estado.jogo ?: "Segunda tela", Modifier.padding(horizontal = 12.dp, vertical = 6.dp),
                style = MaterialTheme.typography.titleMedium)
            if (estado.larguraVideo > 0) {
                Text("${estado.larguraVideo}×${estado.alturaVideo} · ${estado.alvo?.ip ?: ""}",
                    Modifier.padding(horizontal = 12.dp), style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Spacer(Modifier.size(6.dp))
            Button(fechar, Modifier.fillMaxWidth()) { Text("Continuar") }
            TextButton({ modelo.alternarMedidas(); fechar() }, Modifier.fillMaxWidth()) {
                Text(if (estado.mostrarMedidas) "Ocultar números" else "Mostrar números (fps, taxa, RTT)")
            }
            TextButton({ modelo.alternarAtraso(); fechar() }, Modifier.fillMaxWidth()) {
                Text(if (estado.mostrarAtraso) "Ocultar atraso" else "Mostrar atraso (ponta a ponta)")
            }
            TextButton({ fechar(); modelo.desconectar() }, Modifier.fillMaxWidth()) { Text("Desconectar") }
        }
    }
}
