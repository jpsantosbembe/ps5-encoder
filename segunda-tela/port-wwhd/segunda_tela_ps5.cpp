// Segunda tela no Wind Waker HD do PS5: liga a biblioteca da segunda tela (ps5-encoder/segunda-tela) ao runtime.
//
// A imagem do GamePad vem do renderer Vulkan (backend.cpp: composta em 960x540 e lida de volta quando a fence do
// quadro sinaliza); o toque do aparelho volta para o GamePad (input::set_touch, de 0 a 1 na imagem).
//
// Os controles, como no Wii U: o DualSense é só o Pro Controller (KPAD, sempre conectado) e o GamePad é o celular: a
// imagem e o toque, e os botões e analógicos do controle pareado nele (mensagem CONTROLE; o VPADRead os lê em
// wwhd_segunda_tela_gamepad). Quem escolhe o modo é o jogador, nas opções ou na tela de seleção do jogo; o celular
// conectar não troca o modo.
//
// O giroscópio do GamePad é o do celular (mensagem MOVIMENTO, para o módulo motion do port como mais um "controle") e o
// motor dele também (VPADControlMotor -> st_vibrar). No modo GamePad o DualSense não mira (está na mesa, como o Pro
// Controller do Wii U); no modo Pro Controller a mira é dele, como antes, e o movimento do celular não conta.
//
// O lançamento (19/12/2026): ligada sempre (WWHD_SEGUNDA_TELA=1, startup.c), sem aba nem opção; o menu de
// configurações inteiro fica escondido daqui (wwhd_segunda_tela_registrar). O codec é automático: H.265 se o celular o
// decodifica, senão H.264. Avisos para o jogador só pela interface do PS5: notificação do sistema ao conectar e cair, e
// a caixa de mensagem do sistema enquanto o jogo espera o GamePad (o erro 165-0101 do próprio jogo).
//
// Threads e quem faz o quê:
//   thread principal (main, antes do overlay): wwhd_segunda_tela_registrar lê a opção, registra a aba e a camada
//     e acorda o trabalhador;
//   trabalhador (própria): st_ligar / st_desligar (st_desligar faz join nas threads da biblioteca, até uns
//     300 ms: nunca na render, nunca dentro do callback `mudou`, que roda na thread da rede e faria join nela mesma);
//   thread da rede da biblioteca: `mudou`, `toque` e `controle`. Só atômicos e travas curtas; nada de ImGui nem Vulkan;
//   thread principal do jogo (wwhd_segunda_tela_servico, no topo do quadro, interp.cpp): acompanha o modo do
//     gerenciador de controle do jogo e, quando o jogador escolhe jogar sem a segunda tela, passa o jogo ao Pro
//     Controller (chamando a própria função do jogo que troca o controle, como a tela "Seleção de Controle" faz);
//     VPADRead (mesma thread): os botões do GamePad vêm do celular;
//   render: a camada (só marca que o renderer já leu as opções).
//
// O celular caiu com o jogo no GamePad: como no Wii U, o GamePad some para o jogo (o VPADRead responde "sem
// controle", wwhd_segunda_tela_gamepad_ausente) depois de kTolerancia; o jogo reage do jeito dele. Volta sozinho
// quando o celular reconecta.
#include "imgui.h"
#include "input.h"
#include "interp.h"
#include "motion/motion.h"
#include "overlay/extensions.h"
#include "overlay/hostui.h"
#include "runtime.h"
#include "segunda_tela.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

// A notificação do sistema do PS5 (libkernel): o texto em UTF-8; os primeiros bytes do pedido ficam zerados.
struct PedidoNotificacao {
  char reservado[45];
  char texto[3075];
};
extern "C" int sceKernelSendNotificationRequest(int dispositivo, PedidoNotificacao* pedido, size_t tamanho, int flags);

// A caixa de mensagem do sistema do PS5 (libSceMsgDialog com a libSceCommonDialog, 13.60; engenharia reversa de
// 19/12/2026 em ps5-encoder/notas/achados.md). O Open confere os tamanhos, os campos reservados zerados e o magic, que
// usa o endereço do próprio parâmetro (montar no lugar e não copiar); o texto (UTF-8) e os rótulos são copiados por ele.
struct CaixaBase {
  uint64_t tamanho;  // 0x30
  uint8_t reservado[36];
  uint32_t magic;  // 0xC0D1A109 + endereço (32 bits baixos) desta estrutura
};
struct CaixaRotulos {
  const char* botao1;  // < 64 bytes, sem quebra de linha ("" passa)
  const char* botao2;
  uint8_t reservado[32];
};
struct CaixaMensagem {
  int32_t botoes;  // 9: dois botões com rótulo; 6: espera e Cancelar
  int32_t pad;
  const char* texto;      // < 8192 bytes
  CaixaRotulos* rotulos;  // só com 9
  uint8_t reservado[24];
};
struct CaixaParametro {
  CaixaBase base;
  uint64_t tamanho;  // 0x88
  int32_t modo;      // 1: mensagem do jogo
  int32_t pad;
  CaixaMensagem* mensagem;
  void* barra;
  void* sistema;
  int32_t usuario;
  uint8_t reservado[40];
  int32_t pad2;
};
struct CaixaResultado {
  int32_t modo;
  int32_t resultado;  // 0: um botão; 1: voltar (ou Cancelar)
  int32_t botao;      // 1 ou 2
  uint8_t reservado[32];
};
static_assert(sizeof(CaixaBase) == 0x30 && sizeof(CaixaRotulos) == 0x30 && sizeof(CaixaMensagem) == 0x30 &&
                  sizeof(CaixaParametro) == 0x88 && sizeof(CaixaResultado) == 0x2c,
              "caixa do sistema: tamanhos do 13.60");
static_assert(offsetof(CaixaParametro, mensagem) == 0x40 && offsetof(CaixaParametro, usuario) == 0x58,
              "caixa do sistema: campos do 13.60");
extern "C" {
int sceCommonDialogInitialize(void);
// da libSceMsgDialog.native (a de app de PS5; a libSceMsgDialog.sprx é a de jogo de PS4, que o carregador recusa:
// "ABIVERSION mismatch"); o stub libSceMsgDialog.native.prx importa a biblioteca desse nome
int sceMsgDialogInitialize(void);
int sceMsgDialogOpen(const CaixaParametro* parametro);
int sceMsgDialogUpdateStatus(void);
int sceMsgDialogGetResult(CaixaResultado* resultado);
int sceMsgDialogClose(void);
int sceMsgDialogTerminate(void);
int sceUserServiceGetInitialUser(int32_t* usuario);
int sceKernelLoadStartModule(const char* caminho, size_t argc, const void* argv, uint32_t flags, void* opcoes,
                             int* resultado);
const char* sceKernelGetFsSandboxRandomWord(void);
}

namespace segunda_tela_ps5 {
namespace {
// o tamanho do vídeo: 1920x1080 (mais nítido que o 720p ampliado no aparelho, ~2,4 ms a mais no PS5 e a mesma taxa de
// bits, medido em 20/12/2026); WWHD_SEGUNDA_TELA_VIDEO=LxA muda (depuração; lido antes do primeiro quadro, a cópia da
// GPU cria o buffer de leitura uma vez nesse tamanho)
uint32_t kLargura = 1920, kAltura = 1080;
constexpr const char* kChave = "secondScreen";  // settings.ini, só sem WWHD_SEGUNDA_TELA (depuração)

// O gerenciador de controle do jogo (singleton em 101F5088; motion/game_hooks.cpp): o modo em +0x1D0 é 0 com o
// Pro Controller, 1 ou 2 com o GamePad e 3 com os dois (tela de título e de seleção). 02618094(this, modo) troca o
// modo, como a tela "Seleção de Controle" faz (ela pede 1 para o GamePad e 0 para o Pro Controller).
constexpr uint32_t kGerenciador = 0x101F5088, kModo = 0x1D0, kTrocarModo = 0x02618094;
constexpr uint32_t kModoPro = 0, kModoGamePad = 1, kModoDois = 3;
// o celular caiu: quanto tempo até o GamePad sumir para o jogo (uma oscilação curta do Wi-Fi não chega a ele)
constexpr auto kTolerancia = std::chrono::seconds(2);

std::string g_jogo;
bool g_env = false;  // WWHD_SEGUNDA_TELA decide (não grava)
constexpr uint16_t kCodec = 2;  // H.265 preferido: a biblioteca manda H.264 ao celular que não o decodifica
int g_modo_venc = 0;            // WWHD_SEGUNDA_TELA_VENC (o lançamento põe 300; 0 = o padrão da Venc, 100)
int g_bits_venc = 0;            // WWHD_SEGUNDA_TELA_BITS (depuração: 10 = H.265 Main10)
uint32_t g_taxa_venc = 0;       // WWHD_SEGUNDA_TELA_TAXA (depuração: alvo do H.265 em bit/s; 0 = o padrão)
int g_qp_venc = 0;              // WWHD_SEGUNDA_TELA_QP (depuração: QP máximo do quadro-chave; 0 = o da Venc)
int g_qp_p_venc = 0;            // WWHD_SEGUNDA_TELA_QP_P (depuração: QP máximo dos demais quadros; 0 = o da Venc)
bool g_depurar_venc = false;    // WWHD_SEGUNDA_TELA_DEPURAR_VENC (depuração: as mensagens de erro da Venc no klog)
int g_qp_alternar_s = 0;        // WWHD_SEGUNDA_TELA_TESTE_QP (depuração A/B: alterna os QPs acima e os de fábrica)
int g_teste_chave_s = 0;        // WWHD_SEGUNDA_TELA_TESTE_CHAVE (depuração): pede um quadro-chave a cada tantos segundos

// trabalhador: liga ou desliga a biblioteca até ficar como pedido
std::mutex g_mu_trab;
std::condition_variable g_cv_trab;
bool g_querida = false;   // sob g_mu_trab
bool g_aplicada = false;  // sob g_mu_trab
bool g_ocupado = false;   // sob g_mu_trab: o trabalhador está ligando ou desligando
bool g_saindo = false;    // sob g_mu_trab: o título está saindo; nada mais liga
std::atomic<bool> g_querida_vista{false};  // cópia para a aba (render)
std::atomic<bool> g_lib_ligada{false};     // a biblioteca está no ar (o renderer só pergunta com ela ligada)
std::atomic<bool> g_lib_falhou{false};     // o st_ligar falhou: sem celular nesta execução, o DualSense faz os dois papéis

// estado da biblioteca, guardado no próprio callback (st_estado() lido de outra thread é corrida)
std::mutex g_mu;  // trava curta
std::atomic<int> g_estado{ST_DESLIGADA};
std::atomic<bool> g_transmitindo{false};
// quando o celular deixou de transmitir (ou a biblioteca ligou sem ele), em ns de steady_clock
std::atomic<int64_t> g_sem_celular_desde{0};
bool g_ja_transmitiu = false;  // sob g_mu: desde o último st_ligar

// o GamePad: o controle pareado no celular (CONTROLE), lido pelo VPADRead em wwhd_segunda_tela_gamepad
struct EstadoGamePad {
  uint32_t botoes = 0;  // bits do VPAD (os mesmos de input::PadState)
  float lx = 0, ly = 0, rx = 0, ry = 0;
};
std::mutex g_mu_gp;
EstadoGamePad g_gp;  // sob g_mu_gp
// o jogador escolheu jogar sem a segunda tela (caixa do sistema): o GamePad volta para o jogo, que fecha o erro dele
// (165-0101), e com o erro fechado o jogo passa ao Pro Controller. Vale até o jogo sair do GamePad ou o celular voltar
std::atomic<bool> g_jogar_sem{false};
std::atomic<bool> g_erro_aberto{false};  // o jogo mostra o erro do GamePad perdido
// a caixa do sistema funciona: sem ela o GamePad não some para o jogo (o erro dele não é desenhado no PS5, e o jogo
// ficaria parado esperando, sem nada na tela)
std::atomic<bool> g_caixa_ok{false};

// o modo do controle do jogo, visto pela thread do jogo (-1: ainda não lido)
std::atomic<int> g_modo_jogo{-1};
bool modo_gamepad() {
  const int m = g_modo_jogo.load();
  return m == 1 || m == 2;
}

// o celular no módulo de movimento (motion.h), como um controle a mais; os do SDL têm números pequenos
constexpr uint64_t kCelular = 0x5E6A7E1A00000001ull;

int64_t agora_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void registro(const char* linha, void*) { LOG("%s", linha); }
void toque(int apertado, float x, float y, void*) { input::set_touch(apertado != 0, x, y); }

// thread da rede: uma amostra do giroscópio do celular. O módulo de movimento decide (wwhd_segunda_tela_movimento_
// bloqueado) se ela conta: só no modo GamePad
void movimento(uint64_t instante_ns, const float giro[3], const float acel[3], void*) {
  motion::controller_sample(kCelular, instante_ns, giro, acel);
}

// thread da rede: o controle do celular mudou (e tudo zerado quando o aparelho sai)
void controle(uint32_t botoes, int16_t lx, int16_t ly, int16_t rx, int16_t ry, void*) {
  constexpr float k = 1.0f / 32767.0f;
  std::lock_guard<std::mutex> lk(g_mu_gp);
  g_gp = EstadoGamePad{botoes, lx * k, ly * k, rx * k, ry * k};
}

// A notificação do sistema (o balão no canto da tela). Numa thread própria: quem chama (a thread da rede) não pode
// esperar pelo sistema.
void notificar(std::string texto) {
  try {  // chamado de um callback C da biblioteca: uma exceção não pode atravessá-lo
    std::thread([texto = std::move(texto)] {
      PedidoNotificacao pedido{};
      std::snprintf(pedido.texto, sizeof pedido.texto, "%s", texto.c_str());
      const int r = sceKernelSendNotificationRequest(0, &pedido, sizeof pedido, 0);
      LOG("[segunda-tela] notificação \"%s\" (0x%08X)", texto.c_str(), unsigned(r));
    }).detach();
  } catch (...) {
    LOG("[segunda-tela] notificação perdida: sem thread");
  }
}

// ---------------------------------------------------------------- a caixa de mensagem do sistema
// Aberta enquanto o jogo mostra o erro do GamePad perdido (ele o abre quando o VPADRead diz que não há GamePad e o
// fecha quando o celular volta); o botão dela é jogar sem a segunda tela (g_jogar_sem). Uma thread própria: carrega os
// módulos, abre a caixa, acompanha o status (UpdateStatus é obrigatório: é ele que vê o fim) e a fecha.
constexpr int kCaixaTerminou = 3;
constexpr uint32_t kCaixaSistemaJaIniciado = 0x80B80002u, kCaixaJaIniciada = 0x80B80004u,
                   kCaixaOcupada = 0x80B80008u;  // outro diálogo do sistema (o teclado, por exemplo) está aberto
constexpr int kBotoesDois = 9, kBotoesEsperaCancelar = 6;
constexpr const char* kTextoCaixa =
    "A conexão com a segunda tela foi perdida.\n\nAbra o app Segunda tela no celular para continuar.";
constexpr const char* kTextoCaixaEspera =
    "A conexão com a segunda tela foi perdida.\n\nAbra o app Segunda tela no celular para continuar, ou selecione "
    "Cancelar para jogar sem ela.";
constexpr const char* kBotaoJogarSem = "Jogar sem a segunda tela";

std::mutex g_mu_caixa;
std::condition_variable g_cv_caixa;
bool g_caixa_querida = false;  // sob g_mu_caixa: o jogo mostra o erro do GamePad perdido

bool caixa_querida() {
  std::lock_guard<std::mutex> lk(g_mu_caixa);
  return g_caixa_querida;
}

// um módulo do sistema, pelo caminho do sandbox (dentro de um título é o que vale), senão pelo do sistema
int carregar_modulo(const char* nome) {
  char caminho[160];
  int r = -1, resultado = 0;
  const char* palavra = sceKernelGetFsSandboxRandomWord();
  if (palavra && *palavra) {
    std::snprintf(caminho, sizeof caminho, "/%s/common/lib/%s", palavra, nome);
    r = sceKernelLoadStartModule(caminho, 0, nullptr, 0, nullptr, &resultado);
  }
  if (r < 0) {
    std::snprintf(caminho, sizeof caminho, "/system/common/lib/%s", nome);
    r = sceKernelLoadStartModule(caminho, 0, nullptr, 0, nullptr, &resultado);
  }
  LOG("[segunda-tela] %s: módulo 0x%08X", nome, unsigned(r));
  return r;
}

bool caixa_preparar() {
  if (carregar_modulo("libSceCommonDialog.sprx") < 0 || carregar_modulo("libSceMsgDialog.native.sprx") < 0)
    return false;
  const int r = sceCommonDialogInitialize();  // sobe o processo das caixas do sistema
  LOG("[segunda-tela] caixa do sistema: sceCommonDialogInitialize = 0x%08X", unsigned(r));
  return r >= 0 || uint32_t(r) == kCaixaSistemaJaIniciado;
}

enum class Resposta { nenhuma, jogar_sem, voltar, falhou };

// Mostra a caixa até o jogador responder ou o jogo fechar o erro (aí quem fecha é a gente).
Resposta caixa_mostrar(bool espera) {
  int r = sceMsgDialogInitialize();
  while (uint32_t(r) == kCaixaOcupada && caixa_querida()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    r = sceMsgDialogInitialize();
  }
  if (r < 0 && uint32_t(r) != kCaixaJaIniciada) {
    LOG("[segunda-tela] caixa do sistema: sceMsgDialogInitialize = 0x%08X", unsigned(r));
    return uint32_t(r) == kCaixaOcupada ? Resposta::nenhuma : Resposta::falhou;
  }
  int32_t usuario = -1;
  sceUserServiceGetInitialUser(&usuario);
  CaixaRotulos rotulos{};
  rotulos.botao1 = kBotaoJogarSem;
  rotulos.botao2 = "";
  CaixaMensagem mensagem{};
  mensagem.botoes = espera ? kBotoesEsperaCancelar : kBotoesDois;
  mensagem.texto = espera ? kTextoCaixaEspera : kTextoCaixa;
  mensagem.rotulos = espera ? nullptr : &rotulos;
  CaixaParametro p{};
  p.base.tamanho = sizeof p.base;
  p.base.magic = 0xC0D1A109u + uint32_t(reinterpret_cast<uintptr_t>(&p.base));
  p.tamanho = sizeof p;
  p.modo = 1;
  p.mensagem = &mensagem;
  p.usuario = usuario;
  r = sceMsgDialogOpen(&p);
  LOG("[segunda-tela] caixa do sistema aberta (%s): 0x%08X", espera ? "espera e Cancelar" : "dois botões", unsigned(r));
  if (r < 0) {
    sceMsgDialogTerminate();
    return Resposta::falhou;
  }
  bool fechada_por_nos = false;
  int status = 0;
  for (;;) {
    status = sceMsgDialogUpdateStatus();
    if (status == kCaixaTerminou || status < 0) break;
    if (!fechada_por_nos && !caixa_querida()) {
      const int c = sceMsgDialogClose();  // o celular voltou e o jogo fechou o erro
      fechada_por_nos = c >= 0;
      static int falhas = 0;  // a caixa ainda abrindo: tenta de novo no próximo giro, registrando só a 1ª vez
      if (fechada_por_nos || falhas++ == 0)
        LOG("[segunda-tela] caixa do sistema: o jogo fechou o erro, fechando a caixa (0x%08X)", unsigned(c));
      if (fechada_por_nos) falhas = 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(33));
  }
  Resposta resposta = Resposta::nenhuma;
  if (status == kCaixaTerminou && !fechada_por_nos) {
    CaixaResultado res{};
    const int g = sceMsgDialogGetResult(&res);
    LOG("[segunda-tela] caixa do sistema: resposta 0x%08X (resultado %d, botão %d)", unsigned(g), int(res.resultado),
        int(res.botao));
    if (g >= 0) {
      const bool jogar_sem = espera ? res.resultado == 1 : res.resultado == 0 && res.botao == 1;
      resposta = jogar_sem ? Resposta::jogar_sem : Resposta::voltar;
    }
  } else if (status != kCaixaTerminou) {
    LOG("[segunda-tela] caixa do sistema: status 0x%08X", unsigned(status));
  }
  sceMsgDialogTerminate();  // sempre: com ela iniciada, outro diálogo do sistema (o teclado) ficaria ocupado
  return resposta;
}

void thread_caixa() {
  if (!caixa_preparar()) {
    LOG("[segunda-tela] sem a caixa do sistema: sem celular, o GamePad não some para o jogo");
    return;
  }
  g_caixa_ok = true;
  // depuração: WWHD_SEGUNDA_TELA_CAIXA=espera troca os dois botões por espera e Cancelar
  const char* e = std::getenv("WWHD_SEGUNDA_TELA_CAIXA");
  const bool espera = e && !std::strcmp(e, "espera");
  std::unique_lock<std::mutex> lk(g_mu_caixa);
  for (;;) {
    g_cv_caixa.wait(lk, [] { return g_caixa_querida; });
    lk.unlock();
    const Resposta r = caixa_mostrar(espera);
    lk.lock();
    if (r == Resposta::falhou) {
      // sem a caixa o erro do jogo fica invisível: o GamePad volta para o jogo e a caixa não é mais pedida
      LOG("[segunda-tela] caixa do sistema falhou: sem celular, o GamePad não some mais para o jogo");
      g_caixa_ok = false;
      return;
    }
    if (r == Resposta::jogar_sem) {
      LOG("[segunda-tela] caixa do sistema: o jogador escolheu jogar sem a segunda tela");
      // sob g_mu, como o mudou(): o celular que voltou na mesma hora vence (ele zera g_jogar_sem sob g_mu)
      std::lock_guard<std::mutex> trava(g_mu);
      if (!g_transmitindo) g_jogar_sem = true;  // o GamePad volta, o jogo fecha o erro; depois, o Pro Controller
    }
    // o jogo ainda esperando o GamePad (o jogador apertou voltar): a caixa volta em seguida, como o Wii U, que espera o
    // GamePad. Depois de "jogar sem", o jogo fecha o erro no quadro seguinte; se não fechar em 10 s, a caixa volta
    const bool fechou =
        g_cv_caixa.wait_for(lk, std::chrono::seconds(r == Resposta::jogar_sem ? 10 : 1), [] { return !g_caixa_querida; });
    if (!fechou && r == Resposta::jogar_sem) LOG("[segunda-tela] caixa do sistema: o jogo não fechou o erro em 10 s");
  }
}

void caixa_gamepad(bool aberta) {
  {
    std::lock_guard<std::mutex> lk(g_mu_caixa);
    g_caixa_querida = aberta;
  }
  g_cv_caixa.notify_all();
}

// thread da rede (ou a do trabalhador, para ST_DESLIGADA): nada que bloqueie
void mudou(st_estado_t e, void*) {
  g_estado = e;
  const bool transmitindo = e == ST_TRANSMITINDO;
  // o carimbo antes da troca: a thread do jogo nunca vê "sem celular" com o carimbo velho (pularia a tolerância)
  if (!transmitindo && g_transmitindo.load()) g_sem_celular_desde = agora_ns();
  const bool estava = g_transmitindo.exchange(transmitindo);
  char aparelho[64] = "";
  if (transmitindo) st_aparelho(aparelho, sizeof aparelho);
  std::lock_guard<std::mutex> lk(g_mu);
  if (!transmitindo) {
    {
      std::lock_guard<std::mutex> trava(g_mu_gp);
      g_gp = EstadoGamePad{};  // sem celular, nada apertado no GamePad
    }
    motion::controller_gone(kCelular);  // nem movimento
  }
  if (transmitindo) {
    g_jogar_sem = false;
    std::string texto = g_ja_transmitiu ? "Segunda tela conectada de novo" : "Segunda tela conectada";
    if (aparelho[0]) texto += std::string(": ") + aparelho;
    notificar(texto);
    g_ja_transmitiu = true;
  } else if (e == ST_DESLIGADA) {
    g_ja_transmitiu = false;
  } else if (estava) {
    // com o jogo no GamePad quem avisa é a caixa do sistema, quando o jogo mostrar o erro dele (165-0101)
    const int modo = g_modo_jogo;
    if (modo != int(kModoGamePad) && modo != 2) notificar("Segunda tela desconectada");
  }
}

// o nome do título, do param.json dele (nada fixo no código)
std::string nome_do_titulo() {
  std::string nome = "PS5";
  FILE* f = std::fopen("/app0/sce_sys/param.json", "rb");
  if (!f) return nome;
  char buf[16384];
  const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
  std::fclose(f);
  buf[n] = 0;
  const char* p = std::strstr(buf, "\"titleName\"");
  if (p && (p = std::strchr(p + 11, '"'))) {
    const char* fim = std::strchr(p + 1, '"');
    if (fim && fim - p > 1) nome.assign(p + 1, fim);
  }
  return nome;
}

// O ritmo de quadros do jogo, para o controle de taxa do encoder: 30 sem os 60 fps (fps60=0), 60 com eles. Depois que
// o renderer leu o settings.ini (o overlay já desenhou), vale interp::mode(); antes (a partida, no main), o que está
// guardado, como overlay_sdl.cpp lê: WWHD_INTERP / WWHD_TRUE60 / WWHD_INTERP_FPS vencem; sem nada salvo, o PS5 liga
// os 60 fps (load_saved_options).
std::atomic<bool> g_renderer_pronto{false};
uint16_t fps_do_jogo() {
  if (g_renderer_pronto || std::getenv("WWHD_INTERP") || std::getenv("WWHD_TRUE60") || std::getenv("WWHD_INTERP_FPS"))
    return interp::mode() == 0 ? 30 : 60;
  std::string v;
  return hostui::get("fps60", v) && std::atoi(v.c_str()) == 0 ? 30 : 60;
}

void ligar_biblioteca() {
  st_config_t c{};
  c.largura = kLargura;
  c.altura = kAltura;
  c.fps = fps_do_jogo();
  c.jogo = g_jogo.c_str();
  c.toque = toque;
  c.controle = controle;
  c.movimento = movimento;
  c.mudou = mudou;
  c.registro = registro;
  c.audio = 1;  // o alto-falante do GamePad (a mixagem DRC do AX, hle/ax.cpp)
  c.codec = kCodec;
  c.modo_venc = uint16_t(g_modo_venc);
  c.bits_venc = uint16_t(g_bits_venc);
  c.taxa_venc = g_taxa_venc;
  c.qp_venc = uint16_t(g_qp_venc);
  c.qp_p_venc = uint16_t(g_qp_p_venc);
  c.qp_alternar_s = uint16_t(g_qp_alternar_s);
  c.depurar_venc = g_depurar_venc ? 1 : 0;
  g_sem_celular_desde = agora_ns();
  const int r = st_ligar(&c);
  g_lib_ligada = r == 0;
  g_lib_falhou = r != 0;
  if (r) LOG("[segunda-tela] não ligou (%d): o DualSense segue o modo do jogo, como no port sem a segunda tela", r);
}

void trabalhador() {
  std::unique_lock<std::mutex> lk(g_mu_trab);
  for (;;) {
    g_cv_trab.wait(lk, [] { return g_querida != g_aplicada; });
    const bool quer = g_querida && !g_saindo;
    g_ocupado = true;
    lk.unlock();
    if (quer) {
      ligar_biblioteca();
    } else {
      g_lib_ligada = false;  // o renderer para de perguntar antes do join
      st_desligar();
    }
    lk.lock();
    g_aplicada = quer;
    g_ocupado = false;
    g_cv_trab.notify_all();  // wwhd_segunda_tela_sair pode estar esperando
  }
}

// liga ou desliga em tempo de execução; gravar: guarda a escolha no settings.ini (thread principal do host)
void pedir(bool ligada, bool gravar) {
  {
    std::lock_guard<std::mutex> lk(g_mu_trab);
    g_querida = ligada;
  }
  g_querida_vista = ligada;
  g_cv_trab.notify_one();
  LOG("[segunda-tela] %s%s", ligada ? "ligar" : "desligar", gravar ? " (gravado)" : "");
  if (gravar) hostui::post([ligada] { hostui::set(kChave, ligada ? "1" : "0"); });
}

// ---------------------------------------------------------------- camada por cima do jogo (render)
bool camada_quer(std::string&) {
  g_renderer_pronto = true;  // fps_do_jogo: daqui em diante vale interp::mode()
  return false;              // nada desenhado por cima: os avisos são do sistema
}
}  // namespace
}  // namespace segunda_tela_ps5

// A interface com o runtime (main.cpp, interp.cpp) e com o renderer (backend.cpp), em C para não depender dos
// namespaces.
extern "C" {
// main(), thread principal, antes do primeiro quadro do overlay: lê a opção, registra a aba e a camada, e liga.
void wwhd_segunda_tela_registrar(void) {
  using namespace segunda_tela_ps5;
  bool ligada = false;
  const char* e = std::getenv("WWHD_SEGUNDA_TELA");
  if (e && *e) {
    g_env = true;
    ligada = *e != '0';
  } else {
    std::string v;
    ligada = hostui::get(kChave, v) && v == "1";
  }
  if (const char* m = std::getenv("WWHD_SEGUNDA_TELA_VENC")) {
    const int modo = std::atoi(m);
    g_modo_venc = modo > 0 && modo <= 1000 ? modo : 0;
    if (g_modo_venc) LOG("[segunda-tela] modo da Venc: %d", g_modo_venc);
  }
  if (std::getenv("WWHD_SEGUNDA_TELA_DEPURAR_VENC")) {
    g_depurar_venc = true;
    LOG("[segunda-tela] teste: mensagens de erro da Venc no klog");
  }
  if (const char* v = std::getenv("WWHD_SEGUNDA_TELA_VIDEO")) {
    unsigned l = 0, a = 0;
    // só os tamanhos que a biblioteca aceita (st_ligar recusa os outros, e a segunda tela não ligaria)
    if (std::sscanf(v, "%ux%u", &l, &a) == 2 && ((l == 640 && a == 360) || (l == 960 && a == 540) ||
                                                 (l == 1280 && a == 720) || (l == 1920 && a == 1080))) {
      kLargura = l;
      kAltura = a;
      LOG("[segunda-tela] teste: vídeo em %ux%u", l, a);
    } else {
      LOG("[segunda-tela] WWHD_SEGUNDA_TELA_VIDEO=%s ignorado (640x360, 960x540, 1280x720 ou 1920x1080)", v);
    }
  }
  if (const char* b = std::getenv("WWHD_SEGUNDA_TELA_BITS")) {
    g_bits_venc = std::atoi(b) == 10 ? 10 : 0;
    if (g_bits_venc) LOG("[segunda-tela] teste: H.265 em %d bits", g_bits_venc);
  }
  if (const char* t = std::getenv("WWHD_SEGUNDA_TELA_TAXA")) {
    const long v = std::atol(t);
    g_taxa_venc = v >= 1000000 && v <= 50000000 ? uint32_t(v) : 0;
    if (g_taxa_venc) LOG("[segunda-tela] teste: taxa de bits do H.265 %u", g_taxa_venc);
  }
  if (const char* q = std::getenv("WWHD_SEGUNDA_TELA_QP")) {
    const int v = std::atoi(q);
    g_qp_venc = v > 0 && v <= 51 ? v : 0;
    if (g_qp_venc) LOG("[segunda-tela] teste: QP máximo do quadro-chave %d", g_qp_venc);
  }
  if (const char* q = std::getenv("WWHD_SEGUNDA_TELA_QP_P")) {
    const int v = std::atoi(q);
    g_qp_p_venc = v > 0 && v <= 51 ? v : 0;
    if (g_qp_p_venc) LOG("[segunda-tela] teste: QP máximo dos demais quadros %d", g_qp_p_venc);
  }
  if (const char* q = std::getenv("WWHD_SEGUNDA_TELA_TESTE_QP")) {
    const int v = std::atoi(q);
    g_qp_alternar_s = v > 0 && v <= 600 ? v : 0;
    if (g_qp_alternar_s) LOG("[segunda-tela] teste A/B: QP alternado a cada %d s", g_qp_alternar_s);
  }
  if (const char* t = std::getenv("WWHD_SEGUNDA_TELA_TESTE_CHAVE")) {
    g_teste_chave_s = std::atoi(t);
    if (g_teste_chave_s > 0) LOG("[segunda-tela] teste: quadro-chave pedido a cada %d s", g_teste_chave_s);
  }
  g_jogo = nome_do_titulo();
  // o lançamento: o menu de configurações não aparece (sem abas, o touchpad não o abre: aplicar.py, 14)
  for (const auto& aba : overlay::ext::kBuiltinTabs) overlay::ext::hide_tab(aba.id);
  overlay::ext::FrameLayer camada;
  camada.wanted = camada_quer;
  camada.draw = [](float, float) { return false; };
  overlay::ext::add_frame_layer(std::move(camada));
  std::thread(trabalhador).detach();
  std::thread(thread_caixa).detach();
  LOG("[segunda-tela] registrada: %s%s; menu de configurações escondido", ligada ? "ligada" : "desligada",
      g_env ? " (WWHD_SEGUNDA_TELA)" : "");
  if (ligada) pedir(true, false);
}

// Topo do quadro do jogo (hook_0203593C, depois dos save states), thread principal do jogo.
// Os controles, como no Wii U: o DualSense é sempre o Pro Controller (KPAD) e o GamePad (VPAD) é o celular; o modo é
// do jogador (opções e tela de seleção do jogo). Aqui: acompanhar o modo (a caixa do sistema e a ausência do GamePad
// dependem dele) e, quando o jogador escolhe na caixa jogar sem a segunda tela, passar o jogo ao Pro Controller.
void wwhd_segunda_tela_servico(Cpu* c) {
  using namespace segunda_tela_ps5;
  static uint32_t ultimo = ~0u;
  if (g_lib_ligada && !input::pro_controller()) input::set_pro_controller(true);  // o DualSense nunca é o GamePad
  if (g_teste_chave_s > 0 && g_transmitindo.load()) {  // depuração: o pedido de quadro-chave da Venc
    static auto ultimo_pedido = std::chrono::steady_clock::now();
    const auto agora = std::chrono::steady_clock::now();
    if (agora - ultimo_pedido > std::chrono::seconds(g_teste_chave_s)) {
      ultimo_pedido = agora;
      st_pedir_chave();
    }
  }
  const uint32_t ger = ld32(kGerenciador);
  if (ger < mem::kMem2Start || ger >= mem::kMem2End - kModo - 4) return;  // o jogo ainda não criou o gerenciador
  uint32_t modo = ld32(ger + kModo);
  if (modo > kModoDois) return;
  // a biblioteca não subiu: sem o celular, o DualSense faz o papel que o modo do jogo pede (GamePad ou Pro Controller),
  // como no port sem a segunda tela; senão o modo GamePad ficaria sem controle nenhum
  if (g_lib_falhou.load()) {
    const bool pro = modo != kModoGamePad && modo != 2;
    if (input::pro_controller() != pro) {
      input::set_pro_controller(pro);
      LOG("[segunda-tela] sem a segunda tela: o DualSense é o %s (modo %u do jogo)", pro ? "Pro Controller" : "GamePad", modo);
    }
    return;
  }
  // jogar sem a segunda tela: com o erro do GamePad na tela a troca não pega (o jogo só sai dele com o GamePad de volta,
  // como no Wii U); o GamePad já voltou (wwhd_segunda_tela_gamepad_ausente) e, com o erro fechado, o Pro Controller
  // (que o jogo só aceita com um conectado: o DualSense, sempre). Se o jogo não trocar (num carregamento, por
  // exemplo), de novo a cada segundo
  if (g_jogar_sem.load() && !g_erro_aberto.load() && (modo == kModoGamePad || modo == 2)) {
    static auto ultima = std::chrono::steady_clock::time_point{};
    static int tentativas = 0;
    const auto agora = std::chrono::steady_clock::now();
    if (agora - ultima > std::chrono::seconds(1)) {
      ultima = agora;
      guest_call(c, kTrocarModo, {ger, kModoPro});
      const uint32_t antes = modo;
      modo = ld32(ger + kModo);
      if (tentativas++ < 5)
        LOG("[segunda-tela] jogar sem a segunda tela: Pro Controller pedido ao jogo (modo %u -> %u)", antes, modo);
      if (modo != kModoGamePad && modo != 2) tentativas = 0;
    }
  }
  if (modo != ultimo) {
    if (ultimo != ~0u) LOG("[segunda-tela] o jogo trocou o controle: modo %u -> %u", ultimo, modo);
    ultimo = modo;
    g_modo_jogo = int(modo);
    // fora do GamePad a mira volta ao DualSense já (sem esperar o celular ficar quieto)
    if (!modo_gamepad()) motion::controller_gone(kCelular);
    if (modo != kModoGamePad && modo != 2) g_jogar_sem = false;  // escolher o GamePad de novo sem celular traz a caixa
  }
}

// VPADRead (hle/system_stubs.cpp, trecho 16), thread do jogo: os botões e analógicos do GamePad, que é o controle
// pareado no celular (o DualSense é só o Pro Controller). Sem celular, parados.
void wwhd_segunda_tela_gamepad(uint32_t* botoes, float* lx, float* ly, float* rx, float* ry) {
  using namespace segunda_tela_ps5;
  std::lock_guard<std::mutex> lk(g_mu_gp);
  *botoes = g_gp.botoes;
  *lx = g_gp.lx;
  *ly = g_gp.ly;
  *rx = g_gp.rx;
  *ry = g_gp.ry;
}

// padscore (KPAD/WPAD), thread do jogo: com a segunda tela ligada o Pro Controller fica conectado para o jogo, para a
// troca de controle das opções do jogo achar um (o DualSense passa a ele quando o jogo troca de modo)
bool wwhd_segunda_tela_ligada(void) { return segunda_tela_ps5::g_lib_ligada.load(); }

// VPADRead (hle/system_stubs.cpp), thread do jogo: o GamePad sumiu para o jogo? Sim com a segunda tela ligada, o
// jogo no GamePad e nenhum celular transmitindo há kTolerancia (o Wii U com o GamePad desconectado).
bool wwhd_segunda_tela_gamepad_ausente(void) {
  using namespace segunda_tela_ps5;
  const int modo = g_modo_jogo;
  const bool ausente = g_lib_ligada && g_caixa_ok && (modo == int(kModoGamePad) || modo == 2) && !g_transmitindo &&
                       !g_jogar_sem &&
                       agora_ns() - g_sem_celular_desde.load() >= std::chrono::nanoseconds(kTolerancia).count();
  static bool antes = false;
  if (ausente != antes) {
    antes = ausente;
    LOG("[segunda-tela] %s", ausente ? "sem celular: o GamePad some para o jogo (VPADRead sem controle)"
                                     : "o GamePad volta para o jogo");
  }
  return ausente;
}

// O erreula (hle/erreula.cpp), thread do jogo: o jogo abriu (1) ou fechou (0) o erro 165-0101, o do GamePad perdido.
// Enquanto ele está aberto, a caixa de mensagem do sistema fica na tela.
void wwhd_segunda_tela_erro_gamepad(int aberto) {
  LOG("[segunda-tela] o jogo %s o erro do GamePad perdido (165-0101)", aberto ? "mostra" : "fecha");
  segunda_tela_ps5::g_erro_aberto = aberto != 0;
  segunda_tela_ps5::caixa_gamepad(aberto != 0);
}

// A saída do título (catchReturnFromMain, ps5/src/platform.c): desliga e devolve o encoder ao sistema, para a
// gravação de fundo voltar. Nunca de dentro de um callback da biblioteca.
void wwhd_segunda_tela_sair(void) {
  using namespace segunda_tela_ps5;
  {
    // o trabalhador não liga mais e termina o que estava fazendo (um st_ligar no meio religaria depois daqui)
    std::unique_lock<std::mutex> lk(g_mu_trab);
    g_saindo = true;
    g_querida = false;
    g_cv_trab.notify_all();
    g_cv_trab.wait_for(lk, std::chrono::seconds(5), [] { return !g_ocupado; });
  }
  g_lib_ligada = false;
  st_desligar();  // com outro desligamento em curso, espera ele: o encoder volta ao sistema antes de o título sair
}

// Chamado a cada swap: diz se vale compor a imagem deste quadro.
bool wwhd_segunda_tela_quer_quadro(void) {
  return segunda_tela_ps5::g_lib_ligada.load(std::memory_order_acquire) && st_quer_quadro();
}

void wwhd_segunda_tela_tamanho(uint32_t* largura, uint32_t* altura) {
  *largura = segunda_tela_ps5::kLargura;
  *altura = segunda_tela_ps5::kAltura;
}

// A imagem lida de volta; livre (std::atomic<bool>) volta a true quando a biblioteca não precisar mais dela.
// Com a biblioteca desligada ela recusa o quadro e chama liberar na hora.
// capturado: st_agora_us() de quando o quadro foi gravado no command buffer (o jogo produziu a imagem): vai no VIDEO
// e o celular mede o atraso de ponta a ponta
void wwhd_segunda_tela_entregar(const void* pixels, uint32_t largura, uint32_t altura, uint32_t passo, bool bgra,
                                uint64_t capturado, void* livre) {
  st_enviar_quadro_em(pixels, int(largura), int(altura), int(passo), bgra ? 1 : 0, capturado,
                      [](void* l) { static_cast<std::atomic<bool>*>(l)->store(true, std::memory_order_release); }, livre);
}

uint64_t wwhd_segunda_tela_agora(void) { return st_agora_us(); }

bool wwhd_segunda_tela_quer_audio(void) { return st_quer_audio() != 0; }

// O som do alto-falante do GamePad (thread "AX frame", a cada 3 ms): segue para o celular. Medido em 19/12/2026: o jogo
// manda som ao GamePad quase o tempo todo (o GamePad repete o som da TV).
void wwhd_segunda_tela_audio(const int16_t* pcm, int amostras) { st_enviar_audio(pcm, amostras); }

// motion::controller_sample (motion.cpp, trecho 18 do aplicar.py), qualquer thread: a amostra deste aparelho não move
// o GamePad. Com a segunda tela, o GamePad é o celular: no modo GamePad só ele mira; fora dele, só os controles do PS5.
bool wwhd_segunda_tela_movimento_bloqueado(uint64_t aparelho) {
  using namespace segunda_tela_ps5;
  if (!g_lib_ligada.load()) return aparelho == kCelular;
  return (aparelho == kCelular) != modo_gamepad();
}

// VPADControlMotor / VPADStopMotor (system_stubs.cpp, trecho 16), thread do jogo: o motor do GamePad é o do celular.
// Devolve false sem a segunda tela (o port como era: o DualSense faz as vezes do GamePad)
bool wwhd_segunda_tela_vibrar(uint32_t canal, const uint8_t* padrao, uint32_t bits) {
  if (!segunda_tela_ps5::g_lib_ligada.load()) return false;
  if (canal == 0) st_vibrar(padrao, padrao ? int(bits) : 0);
  return true;
}
}
