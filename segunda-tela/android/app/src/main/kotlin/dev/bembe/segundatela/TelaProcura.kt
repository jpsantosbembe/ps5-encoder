package dev.bembe.segundatela

import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp

/** Azul-noite escuro com destaque azul claro, na linha da página de segunda tela do Playtendoh. */
internal val coresSegundaTela = darkColorScheme(
    primary = Color(0xFF80BFFF),
    onPrimary = Color(0xFF07213D),
    primaryContainer = Color(0xFF173A5E),
    onPrimaryContainer = Color(0xFFD3E6FF),
    secondary = Color(0xFFA5B3C7),
    tertiary = Color(0xFFE0B25A),
    background = Color(0xFF090E18),
    onBackground = Color(0xFFE3E8F0),
    surface = Color(0xFF090E18),
    onSurface = Color(0xFFE3E8F0),
    surfaceVariant = Color(0xFF151D2B),
    onSurfaceVariant = Color(0xFFA5B3C7),
    surfaceContainer = Color(0xFF121A27),
    surfaceContainerHigh = Color(0xFF182131),
    outline = Color(0xFF3A475B),
    error = Color(0xFFFFB4AB),
    errorContainer = Color(0xFF4A1C1A),
    onErrorContainer = Color(0xFFFFDAD6),
)

@Composable
internal fun TelaProcura(
    estado: EstadoUi,
    permitido: Boolean,
    negadaDeVez: Boolean,
    pedirPermissao: () -> Unit,
    modelo: SegundaTelaViewModel,
) {
    Row(
        Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 24.dp, vertical = 16.dp),
        horizontalArrangement = Arrangement.spacedBy(24.dp),
    ) {
        Column(Modifier.weight(1.4f).fillMaxSize()) {
            Text("Segunda tela", style = MaterialTheme.typography.headlineMedium, fontWeight = FontWeight.SemiBold)
            Spacer(Modifier.size(4.dp))
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                if (permitido && estado.problemaProcura == null) Pontinhos()
                Text(
                    when {
                        !permitido -> "Sem permissão para a rede local"
                        estado.problemaProcura != null -> estado.problemaProcura
                        else -> "Procurando jogos do PS5 na rede…"
                    },
                    style = MaterialTheme.typography.bodyMedium,
                    color = if (estado.problemaProcura != null) MaterialTheme.colorScheme.error
                    else MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            Spacer(Modifier.size(16.dp))
            if (!permitido) {
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainerHigh)) {
                    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text("O app precisa ver a rede local para achar o PS5 e receber a imagem.")
                        if (negadaDeVez) {
                            Text(
                                "O Android não vai perguntar de novo: ligue o acesso à rede local nas permissões do app.",
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                            Button(pedirPermissao) { Text("Abrir configurações do app") }
                        } else {
                            Button(pedirPermissao) { Text("Permitir acesso à rede local") }
                        }
                    }
                }
            } else if (estado.consoles.isEmpty()) {
                Text(
                    "Nenhum jogo se anunciou ainda. Abra o jogo no PS5 com a segunda tela ligada; " +
                        "o celular precisa estar na mesma rede Wi-Fi.",
                    style = MaterialTheme.typography.bodyMedium,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else {
                LazyColumn(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    items(estado.consoles, key = { it.chave }) { c ->
                        ItemConsole(c, estado.lembrado) { modelo.escolher(c) }
                    }
                }
            }
        }
        Column(
            Modifier.weight(1f).fillMaxSize().verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            estado.aviso?.let { aviso ->
                Card(colors = CardDefaults.cardColors(
                    containerColor = MaterialTheme.colorScheme.errorContainer,
                    contentColor = MaterialTheme.colorScheme.onErrorContainer,
                )) {
                    Row(Modifier.padding(start = 16.dp, end = 4.dp, top = 4.dp, bottom = 4.dp),
                        verticalAlignment = Alignment.CenterVertically) {
                        Text(aviso, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium)
                        TextButton(modelo::esquecerAviso) { Text("OK") }
                    }
                }
            }
            estado.lembrado?.let { l ->
                Card(colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surfaceContainer)) {
                    Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("Reconectar sozinho", Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
                            Switch(estado.reconectarSozinho, modelo::mudarReconexao)
                        }
                        Text(
                            "${l.jogo} em ${l.ip}" + when {
                                !estado.reconectarSozinho -> ""
                                estado.aguardandoReconexao -> " · conecta quando ele aparecer"
                                else -> " · conecta quando ele sumir e voltar"
                            },
                            style = MaterialTheme.typography.bodySmall,
                            color = MaterialTheme.colorScheme.onSurfaceVariant,
                        )
                    }
                }
            }
            Row(Modifier.padding(horizontal = 16.dp), verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text("Mostrar atraso no vídeo", style = MaterialTheme.typography.titleSmall)
                    Text("Do jogo até a tela, medido quadro a quadro (também no menu do vídeo)",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant)
                }
                Switch(estado.mostrarAtraso, { modelo.alternarAtraso() })
            }
            EnderecoManual(estado, modelo, habilitado = permitido)
        }
    }
}

@Composable
private fun ItemConsole(c: ConsoleAchado, lembrado: Lembrado?, escolher: () -> Unit) {
    val ultimo = lembrado != null && lembrado.ip == c.ip && lembrado.jogo == c.anuncio.jogo
    Card(
        Modifier.fillMaxWidth().clickable(onClick = escolher),
        colors = CardDefaults.cardColors(
            containerColor = if (ultimo) MaterialTheme.colorScheme.primaryContainer
            else MaterialTheme.colorScheme.surfaceContainerHigh,
        ),
    ) {
        Row(Modifier.padding(horizontal = 18.dp, vertical = 14.dp), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f)) {
                Text(c.anuncio.jogo.ifBlank { "Jogo sem nome" }, style = MaterialTheme.typography.titleMedium,
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(
                    "${c.ip} · ${c.anuncio.largura}×${c.anuncio.altura}" + if (ultimo) " · último usado" else "",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (c.anuncio.ocupado) {
                Text(
                    "ocupado",
                    Modifier.background(MaterialTheme.colorScheme.tertiary.copy(alpha = 0.16f), CircleShape)
                        .padding(horizontal = 10.dp, vertical = 4.dp),
                    color = MaterialTheme.colorScheme.tertiary,
                    style = MaterialTheme.typography.labelMedium,
                )
            }
        }
    }
}

@Composable
private fun EnderecoManual(estado: EstadoUi, modelo: SegundaTelaViewModel, habilitado: Boolean) {
    var erro by remember { mutableStateOf<String?>(null) }
    val conectar = { erro = modelo.conectarManual() }
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Text("Conectar pelo endereço", style = MaterialTheme.typography.titleSmall)
        OutlinedTextField(
            value = estado.enderecoManual,
            onValueChange = {
                erro = null
                modelo.mudarEnderecoManual(it)
            },
            modifier = Modifier.fillMaxWidth(),
            enabled = habilitado,
            singleLine = true,
            label = { Text("IP:porta") },
            placeholder = { Text("192.168.1.40:51234") },
            isError = erro != null,
            supportingText = { Text(erro ?: "A porta muda cada vez que o jogo abre") },
            keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri, imeAction = ImeAction.Go),
            keyboardActions = KeyboardActions(onGo = { conectar() }),
        )
        Button(conectar, enabled = habilitado && estado.enderecoManual.isNotBlank()) { Text("Conectar") }
    }
}

/** Três pontos respirando, como o "Waiting for video" do Playtendoh. */
@Composable
internal fun Pontinhos(cor: Color = MaterialTheme.colorScheme.primary) {
    val transicao = rememberInfiniteTransition(label = "pontinhos")
    Row(horizontalArrangement = Arrangement.spacedBy(5.dp)) {
        repeat(3) { i ->
            val a by transicao.animateFloat(
                initialValue = 0.25f, targetValue = 1f,
                animationSpec = infiniteRepeatable(tween(700, delayMillis = i * 200), RepeatMode.Reverse),
                label = "ponto$i",
            )
            Box(Modifier.size(5.dp).alpha(a).background(cor, CircleShape))
        }
    }
}
