#!/usr/bin/env python3
"""Aplica a segunda tela na árvore do port do Wind Waker HD (PS5_WindWakerHD, v1.1.0) e guarda os originais.

  aplicar.py RAIZ_DO_PORT DIR_DA_SEGUNDA_TELA

Declarativo: cada arquivo é refeito a partir do original guardado (na 1a vez, o arquivo como estava), aplicando
todos os trechos deste script; só é regravado se o resultado mudou (não força recompilação). Mudar um trecho aqui e
rodar de novo basta. Consequência: edição feita à mão nesses arquivos depois da 1a vez se perde; tudo passa por aqui.
Originais em RAIZ/../meus-patches/orig-segunda-tela/.
"""
import os
import shutil
import sys

raiz, st = sys.argv[1], os.path.abspath(sys.argv[2])
MARCA = 'segunda tela'
orig = os.path.join(os.path.dirname(raiz), 'meus-patches', 'orig-segunda-tela')


def editar(rel, trocas, base=None):
    """base: outra árvore ao lado do port (PS5_Vulkan); o original vai para orig-segunda-tela/<nome da árvore>/."""
    p = os.path.join(base or raiz, rel)
    destino = os.path.join(orig, os.path.basename(base), rel) if base else os.path.join(orig, rel)
    if not os.path.exists(destino):
        if 'segunda_tela' in open(p).read():
            sys.exit(f'{rel}: já tem a segunda tela e não há original guardado em {destino}')
        os.makedirs(os.path.dirname(destino), exist_ok=True)
        shutil.copy2(p, destino)
    s = open(destino).read()
    for velho, novo in trocas:
        if s.count(velho) != 1:
            sys.exit(f'{rel}: trecho aparece {s.count(velho)} vezes no original: {velho[:60]!r}')
        s = s.replace(velho, novo)
    if open(p).read() == s:
        print('em dia:', rel)
        return
    open(p, 'w').write(s)
    print('aplicado:', rel)


# 1. fontes: a cola do port e a biblioteca
editar('vendor/wwhd/CMakeLists.txt', [(
    '''       ${PS5_PORT_DIR}/ps5/src/glyphs_ps5.cpp ${PS5_PORT_DIR}/ps5/src/copier_ps5.cpp)
''',
    '''       ${PS5_PORT_DIR}/ps5/src/glyphs_ps5.cpp ${PS5_PORT_DIR}/ps5/src/copier_ps5.cpp)
  # A segunda tela (ps5-encoder/segunda-tela): o GamePad num aparelho da rede, pelo encoder de hardware
  if(NOT SEGUNDA_TELA_DIR)
    set(SEGUNDA_TELA_DIR $ENV{HOME}/ps5-encoder/segunda-tela)
  endif()
  list(APPEND RUNTIME_SOURCES ${PS5_PORT_DIR}/ps5/src/segunda_tela_ps5.cpp ${SEGUNDA_TELA_DIR}/src/segunda_tela.c
       ${SEGUNDA_TELA_DIR}/src/st_encoder.c ${SEGUNDA_TELA_DIR}/src/st_cor.c
       ${SEGUNDA_TELA_DIR}/src/st_vui.c)
  include_directories(${SEGUNDA_TELA_DIR}/include)
''')])

# 2. link: stubs da libSceVenc, da libSceResourceArbitrator e da caixa de mensagem do sistema (libSceCommonDialog e
# libSceMsgDialog.native), importadas pelo nome e carregadas pelo caminho do sandbox. A caixa de app de PS5 é a
# libSceMsgDialog.native.sprx: módulo libSceMsgDialog, biblioteca libSceMsgDialog.native (o sceKernelDlsym é barrado no
# processo do jogo, 0x80020003); o ps5-native-tool só tirava a biblioteca do nome do módulo: trecho 2b
stubs = ('"$work/link/stubs/libSceVenc.so" "$work/link/stubs/libSceResourceArbitrator.so" '
         '"$work/link/stubs/libSceCommonDialog.so" "$work/link/stubs/libSceMsgDialog.native.so"')
editar('ps5/tools/link-title.sh', [
    ('''stub libSceAgcDriver vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c
''',
     '''stub libSceAgcDriver vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c
# A segunda tela (ps5-encoder/segunda-tela) importa a libSceVenc, a libSceResourceArbitrator e a caixa de mensagem do
# sistema (libSceCommonDialog, libSceMsgDialog.native) pelos nomes
segunda_tela=${SEGUNDA_TELA_DIR:-$HOME/ps5-encoder/segunda-tela}
for library in libSceVenc libSceResourceArbitrator libSceCommonDialog libSceMsgDialog.native; do
    cc -std=c11 -O2 -fPIC -c "$segunda_tela/stubs/$library.c" -o "$work/link/obj/${library}_stub.o"
    "$sdk/bin/prospero-lld" --shared -soname "${library}.prx" \\
        -o "$work/link/stubs/${library}.so" "$work/link/obj/${library}_stub.o"
done
'''),
    ('''    "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so" \\
    "${radv_link_inputs[@]}" \\''',
     f'''    "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so" \\
    {stubs} \\
    "${{radv_link_inputs[@]}}" \\'''),
    ('''    <(for library in "$sdk"/target/lib/*.so "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so"; do''',
     f'''    <(for library in "$sdk"/target/lib/*.so "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so" \\
        {stubs}; do'''),
    ('''    --stub "$work/link/stubs/libSceAgcDriver.so" --module-sdk 0x02000009 \\''',
     '''    --stub "$work/link/stubs/libSceAgcDriver.so" --module-sdk 0x02000009 \\
    --stub "$work/link/stubs/libSceVenc.so" --stub "$work/link/stubs/libSceResourceArbitrator.so" \\
    --stub "$work/link/stubs/libSceCommonDialog.so" --stub "$work/link/stubs/libSceMsgDialog.native.so" \\'''),
])


# 2b. ps5-native-tool (PS5_Vulkan/tooling/native): um stub <módulo>.native.prx importa a biblioteca <módulo>.native
# (a libSceMsgDialog.native.sprx exporta assim); todo outro stub segue com biblioteca = módulo. O build-st.sh recompila
# o tool quando o elf_object.cpp muda.
editar('tooling/native/elf_object.cpp', [
    ('''    const std::size_t dot = soname.find('.');
    return std::string{soname.substr(0, dot)};
}
''', '''    const std::size_t dot = soname.find('.');
    return std::string{soname.substr(0, dot)};
}

// A library a system module exports under a name of its own: libSceMsgDialog.native.sprx (the message box of a PS5
// app) is module libSceMsgDialog, library libSceMsgDialog.native. A stub named <module>.native.prx imports from it
// (ps5-encoder segunda tela); every other stub keeps library == module.
std::string library_from_soname(std::string_view soname, const std::string &module)
{
    const std::size_t slash = soname.find_last_of("/\\\\");
    if (slash != std::string_view::npos)
        soname.remove_prefix(slash + 1);
    return soname == module + ".native.prx" ? module + ".native" : module;
}
'''),
    ('''    stub.library_name = stub.module_name;
''', '''    stub.library_name = library_from_soname(stub.soname, stub.module_name);
'''),
], base=os.path.join(os.path.dirname(raiz), 'PS5_Vulkan'))
# 3. composição da imagem num tamanho dado, num buffer que fica (present.cpp/h)
editar('vendor/wwhd/runtime/src/gfx/vulkan/present.h', [(
    'bool record_screenshot(Screen& screen,Buffer& buffer,uint32_t& width,uint32_t& height,bool& bgra);\n',
    '''bool record_screenshot(Screen& screen,Buffer& buffer,uint32_t& width,uint32_t& height,bool& bgra);
// a segunda tela: a imagem composta em width x height num buffer de leitura que fica (criado na 1a vez)
bool record_segunda_tela(Screen& screen,Buffer& buffer,uint32_t width,uint32_t height,bool& bgra);
''')])
editar('vendor/wwhd/runtime/src/gfx/vulkan/present.cpp', [(
    '''// ---------------------------------------------------------------- gameplay mod HUDs''',
    '''// A segunda tela (ps5/src/segunda_tela_ps5.cpp): como record_screenshot, mas escalada para o tamanho do vídeo
// (filtro linear) e num buffer de leitura que fica entre os quadros
bool record_segunda_tela(Screen& screen,Buffer& buffer,uint32_t width,uint32_t height,bool& bgra) {
 if(!screen.scan||!screen.scan->image||!sampleable(*screen.scan)||!width||!height)return false;
 const bool srgb=screen.scanSrgb;
 Surface target;target.width=width;target.height=height;target.format=srgb?0x41a:0x1a;target.fmt=format_info(target.format,false);
 const VkFormat sf=R.tv.swapchain?R.tv.swapFormat:VK_FORMAT_UNDEFINED;
 if(sf==VK_FORMAT_B8G8R8A8_UNORM||sf==VK_FORMAT_B8G8R8A8_SRGB||sf==VK_FORMAT_R8G8B8A8_UNORM||sf==VK_FORMAT_R8G8B8A8_SRGB)
  target.fmt.pixel=sf;
 bgra=target.fmt.pixel==VK_FORMAT_B8G8R8A8_UNORM||target.fmt.pixel==VK_FORMAT_B8G8R8A8_SRGB;
 create_surface_image(&target,true,VkExtent3D{width,height,1});
 try {
  ComposeQuad q;q.image=screen.scan.get();q.sourceLinear=screen.scanSrgb;q.box={0,0,float(width),float(height)};
  compose(target.image,target.view,target.layout,VkExtent2D{width,height},target.fmt.pixel,{q},
          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,0,false,nullptr,&target.use);
  if(!buffer.buffer)buffer=create_readback_buffer(VkDeviceSize(width)*height*4);
  transition_image(&target,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
  auto cmd=command_buffer();
  VkBufferImageCopy region{};region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};region.imageExtent={width,height,1};
  record::vkCmdCopyImageToBuffer(cmd,target.image,target.layout,buffer.buffer,1,&region);
  derive_dependency(buffer.use,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
  transition_buffer(buffer,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT);
 }catch(...){destroy_surface_image(&target);throw;}
 destroy_surface_image(&target);  // deferred: freed when this submission retired
 return true;
}

// ---------------------------------------------------------------- gameplay mod HUDs''')])

# 4. a cada swap: compõe se a biblioteca quer, entrega quando a fence do quadro sinaliza (backend.cpp)
editar('vendor/wwhd/runtime/src/gfx/vulkan/backend.cpp', [
    ('#include <mutex>\n', '#include <mutex>\n#include <condition_variable>  // a segunda tela: a thread do marcador da GPU\n'),
    ('''namespace {
gfx::PresentPlan completedPresentPlan;''',
     '''#ifdef __PROSPERO__
// A segunda tela (ps5/src/segunda_tela_ps5.cpp, biblioteca em ps5-encoder/segunda-tela): a imagem do GamePad
// composta no tamanho do vídeo dentro do command buffer do quadro, como os screenshots, e entregue à biblioteca
// quando a fence daquele envio sinaliza (sem espera). Três buffers que ficam; um volta a ser usado quando a
// biblioteca termina de ler (livre). No máximo dois quadros a caminho.
extern "C" {
bool wwhd_segunda_tela_quer_quadro(void);
void wwhd_segunda_tela_tamanho(uint32_t* largura, uint32_t* altura);
void wwhd_segunda_tela_entregar(const void* pixels, uint32_t largura, uint32_t altura, uint32_t passo, bool bgra,
                                uint64_t capturado, void* livre);
uint64_t wwhd_segunda_tela_agora(void);
}
namespace {
struct QuadroSegundaTela {
  Buffer buffer{};
  std::atomic<bool> livre{true};
  bool pendente = false, bgra = false;
  uint32_t largura = 0, altura = 0;
  size_t slot = 0;
  uint64_t serial = 0;
  uint64_t capturado = 0;  // quando foi gravado (o quadro do jogo foi para a GPU): o celular mede o atraso a partir dele
  // o valor que a GPU escreve no marcador deste quadro depois da cópia; 0 = nada a entregar. Quem troca o valor por
  // 0 (compare_exchange) é dono da entrega: a thread do marcador ou o render (pela fence), nunca os dois.
  std::atomic<uint32_t> esperado{0};
};
// 4: um no encoder, um na vaga da biblioteca, até dois lidos de volta pela GPU
QuadroSegundaTela quadrosSegundaTela[4];
}  // namespace
// O marcador: depois da cópia, a GPU escreve um número num buffer mapeado (um uint32 por quadro). Uma thread própria o
// lê e entrega o quadro no instante em que a GPU termina, sem depender da fence do slot (que o render reseta e
// reusa: só a thread do render toca nela) nem do próximo draw do jogo (que começa ~20 ms depois do swap).
// Coerência: a thread lê a mesma linha de cache do marcador milhares de vezes por segundo sem clflush; ela só vê o
// valor novo se a memória (HOST_CACHED|HOST_COHERENT do RADV do PS5) for de fato coerente com as escritas da GPU.
// Medido em 19/12/2026: 150 de 150 quadros entregues pelo marcador, então é; e os pixels estão no mesmo tipo de memória.
// (O próprio driver faz clflush na linha do marcador dele por cautela: radv_ps5_queue_poll.)
constexpr uint32_t kSemMarcador = 1u << 31;  // o contador vai de 1 a 2^31-1: a GPU nunca escreve este valor
bool marcadorIndisponivel = false;           // a criação falhou uma vez: não tenta mais (a fence do slot entrega)
Buffer marcadoresSegundaTela{};
std::atomic<const volatile uint32_t*> marcadorMapeado{nullptr};
std::mutex marcadorMu;
std::condition_variable marcadorCv;
static void entregar_ou_soltar(QuadroSegundaTela* novo, QuadroSegundaTela* velhos[], int n) {
  for (int i = 0; i < n; i++) velhos[i]->livre.store(true, std::memory_order_release);
  if (novo)
    wwhd_segunda_tela_entregar(novo->buffer.mapped, novo->largura, novo->altura, novo->largura * 4, novo->bgra,
                               novo->capturado, &novo->livre);
}
static void thread_marcador() {
  for (;;) {
    {
      std::unique_lock<std::mutex> lk(marcadorMu);
      marcadorCv.wait_for(lk, std::chrono::milliseconds(50), [] {
        for (auto& q : quadrosSegundaTela) {
          const uint32_t v = q.esperado.load(std::memory_order_relaxed);
          if (v && v != kSemMarcador) return true;
        }
        return false;
      });
    }
    const volatile uint32_t* m = marcadorMapeado.load(std::memory_order_acquire);
    if (!m) continue;
    QuadroSegundaTela* novo = nullptr;
    QuadroSegundaTela* velhos[4];
    int n = 0;
    bool falta = false;
    for (auto& q : quadrosSegundaTela) {
      uint32_t v = q.esperado.load(std::memory_order_acquire);
      if (!v || v == kSemMarcador) continue;  // sem marcador: a fence do slot entrega, no swap
      if (m[&q - quadrosSegundaTela] != v) {
        falta = true;
        continue;
      }
      std::atomic_thread_fence(std::memory_order_acquire);  // os pixels foram escritos antes do marcador
      if (!q.esperado.compare_exchange_strong(v, 0)) continue;
      if (novo && novo->capturado > q.capturado) {
        velhos[n++] = &q;
        continue;
      }
      if (novo) velhos[n++] = novo;
      novo = &q;
    }
    entregar_ou_soltar(novo, velhos, n);
    if (falta) std::this_thread::sleep_for(std::chrono::microseconds(250));
  }
}
static void gravar_segunda_tela() {
  if (!R.drc.scan || !R.drc.scan->image || !wwhd_segunda_tela_quer_quadro()) return;
  int pendentes = 0;
  for (auto& q : quadrosSegundaTela) pendentes += q.pendente;
  if (pendentes >= 2) return;
  for (auto& q : quadrosSegundaTela) {
    if (q.pendente || !q.livre.load(std::memory_order_acquire)) continue;
    uint32_t w = 0, h = 0;
    wwhd_segunda_tela_tamanho(&w, &h);
    {  // o tamanho em que o jogo desenha o GamePad (só quando muda): diz se vale pedir um vídeo maior
      static uint32_t origemL = 0, origemA = 0;
      const VkExtent3D o = R.drc.scan->extent;
      if (o.width != origemL || o.height != origemA) {
        origemL = o.width;
        origemA = o.height;
        LOG("[segunda-tela] o jogo desenha o GamePad em %ux%u; o vídeo sai em %ux%u", o.width, o.height, w, h);
      }
    }
    try {
      if (!record_segunda_tela(R.drc, q.buffer, w, h, q.bgra)) return;
    } catch (const std::exception& e) {
      LOG("[segunda-tela] composição: %s", e.what());
      return;
    }
    q.largura = w;
    q.altura = h;
    q.slot = R.activeSubmission;
    q.serial = 0;
    q.capturado = wwhd_segunda_tela_agora();
    q.pendente = true;
    q.livre.store(false, std::memory_order_relaxed);
    // o marcador: a cópia termina antes (barreira de transferência) e então a GPU escreve o número deste quadro
    if (marcadorIndisponivel) {
      q.esperado.store(kSemMarcador, std::memory_order_release);
      return;
    }
    try {
      // 64 bytes de marcadores (um uint32 por quadro) + 256 valores de origem: vkCmdFillBuffer não está no loader,
      // então a GPU copia o valor (escrito aqui; a fila vê escritas do host feitas antes do envio) para o marcador
      constexpr VkDeviceSize kOrigem = 64;
      if (!marcadoresSegundaTela.buffer) {
        marcadoresSegundaTela = create_buffer(kOrigem + 256 * 4,
                                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                              VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        std::memset(marcadoresSegundaTela.mapped, 0, kOrigem + 256 * 4);
        marcadorMapeado.store(static_cast<const volatile uint32_t*>(marcadoresSegundaTela.mapped), std::memory_order_release);
        std::thread(thread_marcador).detach();
      }
      static uint32_t contador = 0;
      if (++contador >= kSemMarcador) contador = 1;
      const uint32_t valor = contador;
      const VkDeviceSize origem = kOrigem + VkDeviceSize(valor & 255) * 4;  // reescrito só 256 quadros depois
      static_cast<volatile uint32_t*>(marcadoresSegundaTela.mapped)[origem / 4] = valor;
      end_encoder();
      VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT;
      record::vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                                   0, nullptr);
      VkBufferCopy copia{origem, VkDeviceSize(&q - quadrosSegundaTela) * 4, 4};
      record::vkCmdCopyBuffer(command_buffer(), marcadoresSegundaTela.buffer, marcadoresSegundaTela.buffer, 1, &copia);
      derive_dependency(marcadoresSegundaTela.use, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      transition_buffer(marcadoresSegundaTela, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
      q.esperado.store(valor, std::memory_order_release);
      { std::lock_guard<std::mutex> lk(marcadorMu); }  // a thread ou já viu o valor ou já está no wait: o aviso não se perde
      marcadorCv.notify_one();
    } catch (const std::exception& e) {
      LOG("[segunda-tela] marcador indisponível (a entrega fica no swap): %s", e.what());
      marcadorIndisponivel = true;
      q.esperado.store(kSemMarcador, std::memory_order_release);  // só a fence entrega
    }
    return;
  }
}
// No swap: libera os quadros cuja fence sinalizou (só então a vaga pode ser regravada) e entrega, entre os prontos
// que a thread do marcador ainda não levou (marcador indisponível), só o mais novo; os mais velhos voltam a ficar
// livres sem ir à biblioteca (a imagem seria de antes da que vai). Medido em 19/12/2026: com o marcador, nenhum.
static void recolher_segunda_tela() {
  QuadroSegundaTela* novo = nullptr;
  for (auto& q : quadrosSegundaTela) {
    if (!q.pendente) continue;
    auto& slot = R.submissions[q.slot];
    if (!q.serial) {  // gravado neste swap: o envio daquele slot o leva agora
      q.serial = slot.serial;
      continue;
    }
    if (slot.retainedUnsubmitted && slot.serial == q.serial) continue;
    const bool pronto = !slot.pending || slot.serial != q.serial || vkGetFenceStatus(R.device, slot.fence) == VK_SUCCESS;
    if (!pronto) continue;
    q.pendente = false;
    uint32_t v = q.esperado.load(std::memory_order_acquire);
    if (!v || !q.esperado.compare_exchange_strong(v, 0)) continue;  // a thread do marcador já entregou
    if (novo && novo->serial > q.serial) {
      q.livre.store(true, std::memory_order_release);
      continue;
    }
    if (novo) novo->livre.store(true, std::memory_order_release);
    novo = &q;
  }
  if (novo)
    wwhd_segunda_tela_entregar(novo->buffer.mapped, novo->largura, novo->altura, novo->largura * 4, novo->bgra,
                               novo->capturado, &novo->livre);
}
#endif
namespace {
gfx::PresentPlan completedPresentPlan;'''),
    ('''  service_screenshots();
  const auto swapPhaseStarted=std::chrono::steady_clock::now();''',
     '''  service_screenshots();
#ifdef __PROSPERO__
  recolher_segunda_tela();
#endif
  const auto swapPhaseStarted=std::chrono::steady_clock::now();'''),
    ('''  take_screenshots(plan);
  bool sampled[2] = {};''',
     '''  take_screenshots(plan);
#ifdef __PROSPERO__
  gravar_segunda_tela();
#endif
  bool sampled[2] = {};'''),
    ('''  service_screenshots();  // this frame's: the submission that holds them''',
     '''  service_screenshots();  // this frame's: the submission that holds them
#ifdef __PROSPERO__
  recolher_segunda_tela();
#endif'''),
])

# 5. o build reaplica ps5/patches/wwhd.patch e recusa a árvore se ele não reverter limpo (as mudanças acima tocam
# trechos dele): WWHD_FONTE_PRONTA=1 diz que vendor/wwhd já está pronto
p = os.path.join(raiz, 'ps5/tools/setup-source.sh')
s = open(p).read()
if 'WWHD_FONTE_PRONTA' not in s:
    destino = os.path.join(orig, 'ps5/tools/setup-source.sh')
    os.makedirs(os.path.dirname(destino), exist_ok=True)
    if not os.path.exists(destino):
        shutil.copy2(p, destino)
    velho = '[[ -s $patch ]] || exit 0\n'
    assert s.count(velho) == 1
    s = s.replace(velho, velho + '# vendor/wwhd já com o patch e mudanças locais por cima (segunda tela)\n'
                  '[[ -n ${WWHD_FONTE_PRONTA:-} ]] && exit 0\n')
    open(p, 'w').write(s)
    print('aplicado: ps5/tools/setup-source.sh')

# 6. O lançamento: as escolhas do jogo ficam no código, não no settings.ini nem num menu (o menu fica escondido,
# segunda_tela_ps5.cpp). São as variáveis WWHD_ do próprio runtime: cada uma vence o settings.ini e não é gravada;
# o env.txt (lido logo depois, com sobrescrita) ainda troca qualquer uma, para depurar.
# (A segunda tela não liga daqui: o settings.ini não pode ser lido no construtor; quem liga é o main, 7.)
editar('ps5/src/startup.c', [(
    '   FILE *file = fopen("/app0/env.txt", "r");\n',
    '   /* O lançamento (19/12/2026): as escolhas do jogo, fixas. Cada uma vence o settings.ini e não é gravada; o\n'
    '    * env.txt, lido em seguida, ainda troca qualquer uma (para depurar). O menu de configurações fica escondido\n'
    '    * (segunda_tela_ps5.cpp). */\n'
    '   static const char *const lancamento[][2] = {\n'
    '      {"WWHD_INTERP", "0"},            /* 30 fps, como o original (sem a interpolação de 60) */\n'
    '      {"WWHD_RES_SCALE", "3"},         /* resolução interna 3x */\n'
    '      {"WWHD_ASPECT", "16:9"},\n'
    '      {"WWHD_BLOOM_STRENGTH", "1"},\n'
    '      {"WWHD_AO_MODE", "2"},           /* oclusão com as correções do centro e do ruído */\n'
    '      {"WWHD_AO_HIRES", "1"},\n'
    '      {"WWHD_ANISO", "0"},\n'
    '      {"WWHD_FXAA", "0"},\n'
    '      {"WWHD_SCALE_FILTER", "smooth"},\n'
    '      {"WWHD_VK_PRESENT_MODE", "fifo"}, /* vsync */\n'
    '      {"WWHD_LANGUAGE", "9"},          /* português: com userdata/game-lang/pt-BR, a tradução da comunidade */\n'
    '      {"WWHD_GYRO", "controller"},     /* giroscópio: o do celular no GamePad, o do DualSense no Pro Controller */\n'
    '      {"WWHD_PRO_CONTROLLER", "1"},    /* o DualSense é o Pro Controller; o GamePad é o celular */\n'
    '      {"WWHD_RUMBLE", "1"},\n'
    '      {"WWHD_DRC_MODE", "off"},        /* a tela do GamePad não vai para a TV: é o celular */\n'
    '      {"WWHD_AUDIO_VOLUME", "1"},\n'
    '      {"WWHD_CRASH_RECOVERY", "0"},\n'
    '      {"WWHD_FULL_SAVE_STATES", "0"},\n'
    '      {"WWHD_SEGUNDA_TELA", "1"},\n'
    '      {"WWHD_SEGUNDA_TELA_VENC", "300"}, /* Venc em baixa latência (sem pico do quadro-chave); o celular pede\n'
    '                                           um quadro-chave quando perde a sequência */\n'
    '   };\n'
    '   for (size_t i = 0; i < sizeof lancamento / sizeof lancamento[0]; i++)\n'
    '      set(lancamento[i][0], lancamento[i][1], 0);\n'
    '\n'
    '   FILE *file = fopen("/app0/env.txt", "r");\n')])

# 6b. a saída do título (catchReturnFromMain: toda saída normal passa por ela) desliga a segunda tela e devolve o
# encoder ao sistema
editar('ps5/src/platform.c', [
    ('void\ncatchReturnFromMain(int status)\n{\n',
     '/* a segunda tela (ps5/src/segunda_tela_ps5.cpp): desliga e devolve o encoder */\n'
     'void wwhd_segunda_tela_sair(void);\n'
     '\n'
     'void\ncatchReturnFromMain(int status)\n{\n'
     '   wwhd_segunda_tela_sair();\n'),
])

# 7. o registro: main(), thread principal, antes do render::init e do primeiro quadro do overlay (extensions.h)
editar('vendor/wwhd/runtime/src/main.cpp', [
    ('extern "C" void catchReturnFromMain(int status);\n#endif\n',
     'extern "C" void catchReturnFromMain(int status);\n'
     '// a segunda tela (ps5/src/segunda_tela_ps5.cpp): opção do menu, aba e camada por cima do jogo\n'
     'extern "C" void wwhd_segunda_tela_registrar(void);\n'
     '#endif\n'),
    ('    ps5_fp_ieee();\n#endif\n',
     '    ps5_fp_ieee();\n'
     '    wwhd_segunda_tela_registrar();  // lê secondScreen do settings.ini (WWHD_SEGUNDA_TELA vence) e liga\n'
     '#endif\n'),
])

# 8. o topo do quadro do jogo: o controle do console segue o modo do jogo; com o celular no ar, o jogo passa ao GamePad
editar('vendor/wwhd/runtime/src/interp.cpp', [
    ('extern "C" void hook_0203593C(Cpu* c) {\n',
     '#ifdef __PROSPERO__\n'
     'extern "C" void wwhd_segunda_tela_servico(Cpu* c);  // ps5/src/segunda_tela_ps5.cpp\n'
     '#endif\n'
     'extern "C" void hook_0203593C(Cpu* c) {\n'),
    ('    ss::service(c);  // save states: exact values are back in guest memory, all other threads idle\n',
     '    ss::service(c);  // save states: exact values are back in guest memory, all other threads idle\n'
     '#ifdef __PROSPERO__\n'
     '    wwhd_segunda_tela_servico(c);  // a segunda tela: o controle do console segue o modo do jogo\n'
     '#endif\n'),
])

# 9. display_modes volta ao original: a visão provisória (a imagem do GamePad num canto da TV quando o celular caía)
# saiu em 19/12/2026 à noite; o celular caído agora é o GamePad desconectado para o jogo (12)
editar('vendor/wwhd/runtime/src/gfx/display_modes.h', [])
editar('vendor/wwhd/runtime/src/gfx/display_modes.cpp', [])

shutil.copy2(os.path.join(st, 'port-wwhd', 'segunda_tela_ps5.cpp'), os.path.join(raiz, 'ps5', 'src', 'segunda_tela_ps5.cpp'))
print('copiado: ps5/src/segunda_tela_ps5.cpp')

# 10. o som do alto-falante do GamePad (a mixagem DRC, calculada a cada quadro de áudio em qualquer modo) vai para o
# celular quando ele está tocando (hle/ax.cpp, output_frame)
editar('vendor/wwhd/runtime/src/hle/ax.cpp', [
    ('void output_frame(Cpu* c) {\n',
     '#ifdef __PROSPERO__\n'
     'extern "C" bool wwhd_segunda_tela_quer_audio(void);                       // ps5/src/segunda_tela_ps5.cpp\n'
     'extern "C" void wwhd_segunda_tela_audio(const int16_t* pcm, int amostras);\n'
     '#endif\n'
     'void output_frame(Cpu* c) {\n'),
    ('    final_mix_lr(G.drc48, n_drc, g_post_hist[1], drc_lr);\n',
     '    final_mix_lr(G.drc48, n_drc, g_post_hist[1], drc_lr);\n'
     '#ifdef __PROSPERO__\n'
     '    if (wwhd_segunda_tela_quer_audio()) {  // a segunda tela: o alto-falante do GamePad no celular\n'
     '        int16_t gamepad[kSamples48 * 2];\n'
     '        for (int i = 0; i < kSamples48; ++i)\n'
     '            for (int ch = 0; ch < 2; ++ch) gamepad[i * 2 + ch] = int16_t(std::clamp(drc_lr[ch][i], -32768, 32767));\n'
     '        wwhd_segunda_tela_audio(gamepad, kSamples48);\n'
     '    }\n'
     '#endif\n'),
])

# 11. draw.cpp volta ao original: a conferência a cada draw (19/12/2026, 33 -> 25 ms) foi substituída pelo marcador da
# GPU (trecho 4), que entrega no instante em que a cópia termina (-> 6,5 ms, o tempo de GPU do próprio quadro)
editar('vendor/wwhd/runtime/src/gfx/vulkan/draw.cpp', [])

# 12. o celular caiu com o jogo no GamePad: o GamePad some para o jogo, como no Wii U (VPADRead responde "sem controle",
# VPAD_READ_ERR_NO_CONTROLLER = -2, o que o hardware devolve com o GamePad desligado); o jogo reage do jeito dele
editar('vendor/wwhd/runtime/src/hle/system_stubs.cpp', [
    ('// ---- vpad (GamePad): keyboard / host controllers\nHLE(vpad, VPADRead) {\n',
     '#ifdef __PROSPERO__\n'
     'extern "C" bool wwhd_segunda_tela_gamepad_ausente(void);  // ps5/src/segunda_tela_ps5.cpp\n'
     'extern "C" void wwhd_segunda_tela_gamepad(uint32_t* botoes, float* lx, float* ly, float* rx, float* ry);\n'
     'extern "C" bool wwhd_segunda_tela_vibrar(uint32_t canal, const uint8_t* padrao, uint32_t bits);\n'
     '#endif\n'
     '// ---- vpad (GamePad): keyboard / host controllers\nHLE(vpad, VPADRead) {\n'),
    ('    static uint32_t last_hold = 0;\n    interp::trace_read("VPAD");\n',
     '#ifdef __PROSPERO__\n'
     '    if (wwhd_segunda_tela_gamepad_ausente()) {  // a segunda tela caiu com o jogo no GamePad\n'
     '        if (err) st32(err, (uint32_t)-2);  // VPAD_READ_ERR_NO_CONTROLLER: o GamePad desligado\n'
     '        ret(c, 0);\n'
     '        return;\n'
     '    }\n'
     '#endif\n'
     '    static uint32_t last_hold = 0;\n    interp::trace_read("VPAD");\n'),
    # 16. o GamePad é o controle pareado no celular (CONTROLE): o DualSense é só o Pro Controller, e no lugar dos botões
    # parados do GamePad entram os do celular
    ('        p.buttons = 0;\n        p.lx = p.ly = p.rx = p.ry = 0;\n    } else if (!repeat) {\n',
     '        p.buttons = 0;\n        p.lx = p.ly = p.rx = p.ry = 0;\n'
     '#ifdef __PROSPERO__\n'
     '        wwhd_segunda_tela_gamepad(&p.buttons, &p.lx, &p.ly, &p.rx, &p.ry);  // segunda tela: o controle do celular\n'
     '#endif\n'
     '    } else if (!repeat) {\n'),
    # o motor do GamePad é o do celular: com a segunda tela, o padrão vai para ele, e o DualSense (Pro Controller) não
    # vibra pelo GamePad
    ('    TRACE("[pad] VPADControlMotor(%u, %u bits)", chan, nbits);\n'
     '    rumble::gamepad_pattern(chan, pattern ? bits : nullptr, nbits);\n',
     '    TRACE("[pad] VPADControlMotor(%u, %u bits)", chan, nbits);\n'
     '#ifdef __PROSPERO__\n'
     '    if (!wwhd_segunda_tela_vibrar(chan, pattern ? bits : nullptr, nbits))  // segunda tela: o motor do celular\n'
     '#endif\n'
     '    rumble::gamepad_pattern(chan, pattern ? bits : nullptr, nbits);\n'),
    ('HLE(vpad, VPADStopMotor) { rumble::gamepad_stop(arg(c, 0)); }\n',
     '#ifdef __PROSPERO__\n'
     'HLE(vpad, VPADStopMotor) {\n'
     '    if (!wwhd_segunda_tela_vibrar(arg(c, 0), nullptr, 0)) rumble::gamepad_stop(arg(c, 0));  // segunda tela\n'
     '}\n'
     '#else\n'
     'HLE(vpad, VPADStopMotor) { rumble::gamepad_stop(arg(c, 0)); }\n'
     '#endif\n'),
])

# 13. o que o jogo pede ao visualizador de erros do sistema (erreula): o pedido inteiro, a confirmação automática e
# o fechamento, para ver como o jogo reage ao GamePad desconectado
editar('vendor/wwhd/runtime/src/hle/erreula.cpp', [
    ('    LOG("[erreula] error %u (type %u): %s %s", ld32(a + 0x10), ld32(a + 0x0), u16(ld32(a + 0x24)).c_str(), u16(ld32(a + 0x18)).c_str());\n',
     '    LOG("[erreula] error %u (type %u): %s %s", ld32(a + 0x10), ld32(a + 0x0), u16(ld32(a + 0x24)).c_str(), u16(ld32(a + 0x18)).c_str());\n'
     '    LOG("[erreula] AppearArg %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X %08X lr=%08X", ld32(a), ld32(a + 4),\n'
     '        ld32(a + 8), ld32(a + 0xC), ld32(a + 0x10), ld32(a + 0x14), ld32(a + 0x18), ld32(a + 0x1C), ld32(a + 0x20),\n'
     '        ld32(a + 0x24), ld32(a + 0x28), ld32(a + 0x2C), c->lr);\n'),
    ('ERREULA(ErrEulaDisappearError__3RplFv) {\n    if (g_state == kVisible) set_state(kDisappearing);\n}\n',
     'ERREULA(ErrEulaDisappearError__3RplFv) {\n'
     '    LOG("[erreula] o jogo fecha o erro (estado %u, confirmado %d)", (unsigned)g_state, (int)g_decided);\n'
     '#ifdef __PROSPERO__\n'
     '    if (g_code == kGamePadPerdido) wwhd_segunda_tela_erro_gamepad(0);\n'
     '#endif\n'
     '    g_code = 0;\n'
     '    if (g_state == kVisible) set_state(kDisappearing);\n}\n'),
    ('#define ERREULA(name) HLE(erreula, name)\n',
     '#define ERREULA(name) HLE(erreula, name)\n'
     '\n'
     '// O erro que o jogo mostra (0: nenhum). 165-0101 é o do GamePad perdido: o jogo o pede quando o VPADRead diz que\n'
     '// não há GamePad e o fecha quando ele volta; no PS5 a segunda tela mostra a caixa de mensagem do sistema.\n'
     'static uint32_t g_code = 0;\n'
     'constexpr uint32_t kGamePadPerdido = 1650101;\n'
     '#ifdef __PROSPERO__\n'
     'extern "C" void wwhd_segunda_tela_erro_gamepad(int aberto);  // ps5/src/segunda_tela_ps5.cpp\n'
     '#endif\n'),
    ('        ld32(a + 0x24), ld32(a + 0x28), ld32(a + 0x2C), c->lr);\n',
     '        ld32(a + 0x24), ld32(a + 0x28), ld32(a + 0x2C), c->lr);\n'
     '#ifdef __PROSPERO__\n'
     '    if (g_code == kGamePadPerdido && ld32(a + 0x10) != kGamePadPerdido) wwhd_segunda_tela_erro_gamepad(0);\n'
     '#endif\n'
     '    g_code = ld32(a + 0x10);\n'
     '#ifdef __PROSPERO__\n'
     '    if (g_code == kGamePadPerdido) wwhd_segunda_tela_erro_gamepad(1);\n'
     '#endif\n'),
    ('ERREULA(ErrEulaCreate__3RplFPUcQ3_2nn7erreula10RegionTypeQ3_2nn7erreula8LangTypeP8FSClient) { set_state(kHidden); ret(c, 1); }\n'
     'ERREULA(ErrEulaDestroy__3RplFv) { set_state(kHidden); }\n',
     '// Create e Destroy também tiram o erro da tela: a caixa do sistema não fica presa a um erro que sumiu\n'
     'static void sem_erro() {\n'
     '#ifdef __PROSPERO__\n'
     '    if (g_code == kGamePadPerdido) wwhd_segunda_tela_erro_gamepad(0);\n'
     '#endif\n'
     '    g_code = 0;\n'
     '}\n'
     'ERREULA(ErrEulaCreate__3RplFPUcQ3_2nn7erreula10RegionTypeQ3_2nn7erreula8LangTypeP8FSClient) { sem_erro(); set_state(kHidden); ret(c, 1); }\n'
     'ERREULA(ErrEulaDestroy__3RplFv) { sem_erro(); set_state(kHidden); }\n'),
    ('    else if (g_state == kVisible && !g_decided && elapsed() > 1.0) g_decided = true;\n',
     '    else if (g_state == kVisible && !g_decided && elapsed() > 1.0) {\n'
     '        g_decided = true;\n'
     '        LOG("[erreula] confirmado automaticamente");\n'
     '    }\n'),
])

# 14. sem nenhuma aba no menu (o lançamento do PS5 esconde todas: segunda_tela_ps5.cpp), o atalho de configurações
# (touchpad) não abre um menu vazio; os atalhos da plataforma (extensions.h) seguem
editar('vendor/wwhd/runtime/src/overlay/overlay.cpp', [(
    '    static SettingsShortcut shortcut;\n    const auto action = shortcut.poll(',
    '    if (ext::tabs().empty()) return;  // nenhuma aba: nada a abrir\n'
    '    static SettingsShortcut shortcut;\n    const auto action = shortcut.poll(')])

# 15. o Pro Controller fica conectado para o jogo com a segunda tela ligada, como um Pro Controller pareado no Wii U.
# O jogo só aceita trocar para ele (02618094 com o modo 0: o canal 0 do KPAD com o tipo 31) se houver um conectado; com
# o DualSense no papel do GamePad (modo 1/2), escolher "Pro Controller" nas opções do jogo pedia para conectar um e
# nada respondia. Nesse papel o Pro Controller fica parado (sem botões nem vibração); o DualSense passa a ele quando o
# jogo troca de modo (wwhd_segunda_tela_servico).
editar('vendor/wwhd/runtime/src/hle/padscore.cpp', [
    ('''namespace {
constexpr int32_t kWpadErrNone = 0, kWpadErrNoController = -1;
''', '''#ifdef __PROSPERO__
extern "C" bool wwhd_segunda_tela_ligada(void);  // ps5/src/segunda_tela_ps5.cpp
#endif
namespace {
constexpr int32_t kWpadErrNone = 0, kWpadErrNoController = -1;
'''),
    ('''bool connected(uint32_t chan) { return chan == 0 && input::pro_controller(); }
''', '''#ifdef __PROSPERO__
bool connected(uint32_t chan) { return chan == 0 && (input::pro_controller() || wwhd_segunda_tela_ligada()); }
#else
bool connected(uint32_t chan) { return chan == 0 && input::pro_controller(); }
#endif
'''),
    ('''    if (connected(chan)) {
        TRACE("[pad] WPADControlMotor(%u, %u) -> %s", chan, cmd, cmd ? "rumble" : "stop");''',
     '''    if (connected(chan) && input::pro_controller()) {  // segunda tela: no papel do GamePad, o Pro Controller fica parado
        TRACE("[pad] WPADControlMotor(%u, %u) -> %s", chan, cmd, cmd ? "rumble" : "stop");'''),
    ('''    static uint32_t last = 0;
    static input::PadState last_p;
    const bool repeat = interp::repeat_input();
    input::PadState p = repeat ? last_p : crashrec::read(1);''',
     '''    static uint32_t last = 0;
    static input::PadState last_p;
    if (!input::pro_controller()) {  // segunda tela: o DualSense é o GamePad; o Pro Controller conectado e parado
        last = 0;
        memset(mem::ptr(st), 0, 0xF0);
        st8(st + 0x5C, kDevURCC);
        st8(st + 0x5F, kFormatURCC);
        st32(st + 0x7C, 1);
        st32(st + 0x80, 1);
        if (err) st32(err, kKpadErrNone);
        ret(c, 1);
        return;
    }
    const bool repeat = interp::repeat_input();
    input::PadState p = repeat ? last_p : crashrec::read(1);'''),
])

# 17. o touchpad do DualSense é o − (Select) do Pro Controller. No port ele abria o menu de configurações (o Home do
# host), que no lançamento fica escondido (wwhd_segunda_tela_registrar): sem isso o Pro Controller não tinha −, que o
# GamePad (o controle do celular) tem. Segurar o − não abre nada: sem abas, o atalho de configurações não age.
editar('vendor/wwhd/runtime/src/platform/input_sdl.cpp', [
    ('''#ifdef __PROSPERO__
  // PlayStation 5: the touchpad button (the pad driver's Back) opens and closes Settings, as Home
  // does elsewhere: the PS button is the console's, and the game's Minus only switches a Wii U to
  // its GamePad's screen, which a console with one screen has no use for
  button(SDL_GAMEPAD_BUTTON_BACK,kPadHome);
#else''', '''#ifdef __PROSPERO__
  // segunda tela: o touchpad (o Back do driver do pad) é o − do Pro Controller (o menu de configurações, que ele
  // abria, fica escondido no lançamento)
  button(SDL_GAMEPAD_BUTTON_BACK,kPadOptions);
#else'''),
])

# 18. o giroscópio do GamePad: com a segunda tela, o celular (wwhd_segunda_tela_movimento_bloqueado). No modo GamePad
# só o movimento dele move o GamePad virtual; fora dele, só o dos controles do PS5 (o DualSense, como antes)
editar('vendor/wwhd/runtime/src/motion/motion.cpp', [
    ('''void controller_sample(uint64_t device, uint64_t t_ns, const float gyro[3], const float accel[3]) {
    Vec3 g, a;''', '''#ifdef __PROSPERO__
}  // namespace motion
extern "C" bool wwhd_segunda_tela_movimento_bloqueado(uint64_t aparelho);  // ps5/src/segunda_tela_ps5.cpp
namespace motion {
#endif
void controller_sample(uint64_t device, uint64_t t_ns, const float gyro[3], const float accel[3]) {
#ifdef __PROSPERO__
    if (wwhd_segunda_tela_movimento_bloqueado(device)) return;  // segunda tela: no GamePad, só o celular mira
#endif
    Vec3 g, a;'''),
])
