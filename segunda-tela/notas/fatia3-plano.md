# Fatia 3: a segunda tela no menu do jogo, com pausa ao cair

Plano escrito em 19/12/2026 a partir da leitura da árvore da VM (`ssh build-ps5`, `~/wwhd-ps5/PS5_WindWakerHD`,
v1.1.0 com o `aplicar.py` já aplicado) e da biblioteca em `ps5-encoder/segunda-tela`. Nada foi editado nem
compilado. Caminhos `runtime/...` abaixo são `vendor/wwhd/runtime/src/...` na VM.

Decisões do dono que este plano segue e não reabre: tudo dentro do jogo, sem serviço externo; configuração e
pareamento no menu de configurações do port; se a segunda tela cair, o jogo pausa como no Wii U e pede para
reconectar, com a opção "continuar sem a segunda tela", que põe a imagem do GamePad na TV.

## O que a leitura mostrou

### 1. O menu de configurações

É o overlay Dear ImGui do runtime, `runtime/overlay/overlay.cpp` (2295 linhas), descrito em
`runtime/overlay/overlay.h:1-13`. Abre segurando Select/Minus meio segundo (`overlay/settings_shortcut.h:10-22`); no
DualSense o Select é o clique do touchpad (`ps5/sdl/SDL_ps5joystick.c:252-253`). As abas são funções:
`tab_graphics()` em `overlay.cpp:698` tem o FPS (`heading("Frame rate")` em `:753`, rádios em `:755-760`), e
`tab_about()` em `overlay.cpp:1742` tem o idioma (`heading("Console language ...")` em `:1762`, gravação em
`choose_language()` `:1733-1738`).

Não existe tradução do menu. Todo o texto do overlay é inglês literal. O "PT-BR" do port é o texto do jogo: um pack
de tradução oferecido como idioma do console "Portuguese (Brazil)" (`game_languages.h`, patch em
`~/wwhd-ps5/meus-patches/edit_lang.py`). A aba nova pode ser escrita direto em português. A fonte no PS5 é a
padrão do ImGui (`overlay.cpp:276-306`: nenhum dos TTFs candidatos existe no console, cai em
`AddFontDefaultVector`), que cobre Latin-1. Acentos e ç funcionam; reticências "…" e travessão "—" não, então
usar "..." e "-".

Uma opção nova não precisa mexer no `overlay.cpp`: há uma API de extensões para ports em
`runtime/overlay/extensions.h`:
- `add_tab(Tab, before_id)` (`:42-53`): aba própria com `draw` chamada na thread de render;
- `add_shortcut(Shortcut)` (`:80-81`): função chamada a cada poll do controle, na thread de input, com todos os
  botões (`PadValues`); se devolve true, toma a entrada daquele poll e o jogo não vê nada;
- `add_frame_layer(FrameLayer)` (`:92-100`): desenho por cima do jogo com o menu fechado, e um `toast` de uma
  linha;
- o registro tem que acontecer na thread principal, antes do primeiro quadro do overlay (`:5-8`). Hoje o port
  do PS5 não registra nada (nenhum `ext::` em `ps5/src`).

Persistência: `hostui::get/set` (`runtime/overlay/hostui.h:15-18`). No PS5 o host é o SDL
(`runtime/gfx/vulkan/overlay_sdl.cpp`), que guarda tudo em `<config dir>/settings.ini` (`:38-41`), chave=valor,
gravado inteiro a cada `set` (`:56-69`, `:161-166`). O config dir é `/app0/userdata` (`ps5/src/startup.c:49-52`).
As chaves existentes são em inglês camelCase (`drcMode`, `proController`, `language`). Convenção do overlay: a aba
desenha na thread de render e manda a mudança para a thread principal com `hostui::post` (`hostui.h:13`), que
roda em `hostui::run_posted()` no laço do SDL (`gfx/vulkan/backend.cpp:4114`). Variável `WWHD_*` do `env.txt`
vence o salvo e não é gravada.

O valor chega ao código lendo `hostui::get` (qualquer thread). `main.cpp` já faz isso cedo
(`start_log_file`, `runtime/main.cpp:329-337`), então ler o `settings.ini` em `main()` é seguro. No construtor de
`startup.c` não é: o mapa e o mutex de `overlay_sdl.cpp` podem ainda não estar construídos (ordem de
inicialização estática). Hoje a segunda tela liga no construtor (`startup.c:79`), só pelo env.

### 2. Pausa e aviso por cima

O menu de configurações não pausa o jogo. `overlay.h:5-6`: "While it is open the game sees no buttons (it keeps
running)". Aberto, ele só toma a entrada (`overlay.cpp:2008-2009` `captures()`; `platform/input_sdl.cpp:913`
zera o pad do jogo). Não há função de pausa pronta no runtime.

O que existe para congelar o jogo é o mecanismo dos save states:
- `threads::quiesce()` / `threads::thaw()` (`runtime/runtime.h:110-116`, `threads.cpp:1302-1346`): chamado pela
  thread principal do jogo entre quadros, para todas as outras threads do jogo num ponto de espera e as mantém
  presas até o `thaw`. As threads de serviço (alarmes, quadro de áudio AX) também param em `service_begin`
  (`runtime.h:102-104`). Pode falhar se alguma thread não parar dentro do prazo; aí chama `thaw` e tenta no
  quadro seguinte (`savestate.cpp:468-473`). No PS5 o "entry parking" está desligado (patch do
  `threads.cpp`, `ps5/patches/wwhd.patch:2438`), então só valem as esperas normais (`entry_mode = 0`);
- o ponto seguro para isso é o topo da função por quadro do jogo, `hook_0203593C` em `runtime/interp.cpp:1000`,
  onde o save state já é atendido (`ss::service(c)`, `interp.cpp:1036`);
- o relógio do jogo continua andando durante o congelamento (`timebase::guest_now`, `threads.cpp:54`); o load
  de save state o recoloca com `set_guest_now` (`threads.cpp:57`, `:1690`). O ritmo de vsync não dispara para
  compensar atraso longo: ele move a grade (`gx2/vsync_pacing.h:10-19`).

Congelado, o jogo para de mandar comandos GX2 e a thread de render (`gx2/gx2_core.cpp:227-250`) fica parada no
`wait` sem timeout. O overlay só é montado dentro de `swap()` (`gfx/vulkan/backend.cpp:2765`), então sem trocas
nada é desenhado e o aviso não apareceria. Há um precedente para apresentar sem o jogo:
`present_completed_frame_while_pipeline_pending()` (`backend.cpp:2668-2692`), que reapresenta o último quadro
completo (`completedPresentPlan`, guardado em `:2812-2813`) até 60 vezes por segundo enquanto um pipeline compila.
Ele não remonta o overlay (usa o `overlayDraw` velho, `gfx/vulkan/present.cpp:406`).

Aviso modal com botões: o `FrameLayer` desenha, mas a navegação do ImGui por controle só é alimentada com o menu
aberto (`overlay.cpp:2197`, `feed(..., open && ...)`), e as camadas só desenham com o menu fechado
(`overlay.cpp:2162-2170`). Então o aviso tem que ter a própria seleção: o `Shortcut` lê o direcional e os botões
(`input_map.h:33-39`: `kPadDUp`, `kPadDDown`, `kPadA`, `kPadB`...; botão de confirmar pelo mesmo
`input_map::face_input(kA)` que o menu usa, `overlay.cpp:2193`), devolve true para tomar a entrada, e o
`FrameLayer` desenha os botões com o item escolhido destacado. Com o shortcut tomando a entrada, o jogo não vê
botões (`input_sdl.cpp:677-678`), mesmo antes do congelamento pegar.

### 3. Modo de exibição em tempo de execução

`gfx/display_modes.h:24`: `kDrcWindow, kDrcPip, kDrcAuto, kDrcOff, kDrcGamePad`. O modo é um atômico
`gfx::g_mode` (`:31`) lido a cada apresentação por `display_plan()` (`display_modes.cpp:502-535`), então trocar
vale no quadro seguinte. `WWHD_NO_GAMEPAD=1` (`startup.c:54`) só esconde a janela separada
(`input_sdl.cpp:445`); sem janela o modo padrão vira `off` (`overlay_sdl.cpp:249`). PiP, auto e "só o GamePad"
funcionam no PS5.

Duas formas de trocar:
- `hostui::set_drc_mode(m)` (`overlay_sdl.cpp:304-310`): troca e grava `drcMode` no `settings.ini`. Não serve
  para a troca provisória;
- `gfx::display_set_mode(m)` (`display_modes.cpp:152-156`): troca sem gravar. Mas qualquer outra gravação de
  exibição (canto ou tamanho do PiP) grava o modo do momento (`overlay_sdl.cpp:77-89`, via
  `display_saved_mode()`).

O runtime já resolve isso para a "tela do GamePad na pausa": guarda o modo a que volta em `g_pause_restore` e
`display_saved_mode()` devolve esse em vez do atual (`display_modes.cpp:159-183`). A troca provisória da segunda
tela deve copiar esse padrão.

Ponto importante do PS5: o controle é um Pro Controller por padrão (`input_sdl.cpp:865-874`) e o port força o
jogo a nunca escolher o GamePad (`ps5/src/controller_ps5.cpp:1-28`). Como Pro Controller, o jogo põe menu de
pausa, inventário e mapa na TV, e a tela do GamePad fica sem uso. A segunda tela só tem sentido com o controle
como GamePad (`input::set_pro_controller(false)`, o que a aba Controls faz em `overlay.cpp:1491-1495`).

### 4. Em que thread chega o `mudou`

`mudar_estado()` (`segunda-tela/src/segunda_tela.c:78-83`) chama o callback na thread que mudou o estado, sem
trava nenhuma:
- thread da rede (`thread_rede`, `:356`; `sessao`, `:241`): `ST_CONECTANDO` (`:306`), `ST_SEM_ENCODER` (`:321`),
  `ST_TRANSMITINDO` (`:333`), `ST_ENCODER_RETOMADO` (`:346`), `ST_SEM_REDE` (`:407`), `ST_ESPERANDO` (`:413` e
  `:435`, este é o "aparelho saiu");
- `ST_DESLIGADA` chega na thread de quem chamou `st_desligar()` (`:581`), depois dos `join`.

Consequências: o callback não pode bloquear (a thread da rede também atende o toque), não pode chamar
`st_desligar()` (faria `join` em si mesma: deadlock) e não pode tocar em ImGui, Vulkan nem `gfx::g_mode`. O
`toque` chega na mesma thread. Depois de `SEM_ENCODER` ou `ENCODER_RETOMADO` o estado fica parado até o próximo
aparelho conectar (`:435`). `g_estado` é `volatile`, não atômico, então ler `st_estado()` de outra thread é
corrida de dados formal; melhor guardar o estado no próprio callback.

Detecção de queda: com o celular sumindo sem fechar a conexão (Wi-Fi caiu), só o `send` do vídeo percebe, quando
o buffer enche e estoura o `SO_SNDTIMEO` de 2 s (`:387`). Dá uns 2 a 3 s. Não há timeout de
leitura do lado do PS5.

## Desenho

Uma máquina de estados pequena em `ps5/src/segunda_tela_ps5.cpp`, protegida por um mutex, com três entradas:
callback da biblioteca (thread da rede), botões do aviso (thread de input) e o serviço por quadro (thread
principal do jogo).

```
Estados da cola: DESLIGADA, ESPERANDO_PRIMEIRA, CONECTADA, CAIU_PAUSADA, SEM_SEGUNDA_TELA
DESLIGADA          --opção ligada-------------------> ESPERANDO_PRIMEIRA
ESPERANDO_PRIMEIRA --TRANSMITINDO-------------------> CONECTADA (controle vira GamePad)
CONECTADA          --ESPERANDO/RETOMADO/SEM_REDE/SEM_ENCODER--> CAIU_PAUSADA (pausa + aviso)
CAIU_PAUSADA       --TRANSMITINDO-------------------> CONECTADA (despausa sozinho)
CAIU_PAUSADA       --"Continuar sem a segunda tela"-> SEM_SEGUNDA_TELA (despausa, GamePad na TV)
SEM_SEGUNDA_TELA   --TRANSMITINDO-------------------> CONECTADA (volta o modo de antes)
qualquer           --opção desligada----------------> DESLIGADA (despausa, volta Pro Controller)
```

O servidor continua no ar em `SEM_SEGUNDA_TELA`: o celular pode voltar a qualquer hora.

### Pausa

1. O callback marca `pausa_pedida` e acorda uma condvar.
2. No topo de `hook_0203593C`, logo depois de `ss::service(c)`, um gancho `wwhd_segunda_tela_servico(c)` (só
   `__PROSPERO__`): se há pausa pedida, guarda `timebase::guest_now()`, chama `threads::quiesce(250, busy, 0, 0)`.
   Falhou: `thaw()`, segue o quadro e tenta no próximo (o aviso já está na tela e a entrada já está tomada).
   Deu certo: `audio::flush()` (descarta o resto do áudio na fila) e espera na condvar até a pausa acabar;
   depois `thaw()` e `timebase::set_guest_now(salvo)`, para o jogo não ver o tempo parado (alarmes atrasados
   disparando juntos).
3. Enquanto `pausa_ativa`, a thread de render reapresenta o último quadro com o overlay remontado:
   em `render_thread_main` (`gx2_core.cpp:227-250`), o `g_q_cv.wait` vira `wait_for(16 ms)` quando a pausa está
   ativa, e no timeout chama, sob `g_exec_mutex`, uma função nova do backend, `present_paused_frame()`, feita a
   partir de `present_completed_frame_while_pipeline_pending()` mais
   `set_overlay_draw(overlay::frame(...))` com as dimensões de `completedPresentPlan`. Assim o aviso e o próprio
   menu de configurações funcionam com o jogo parado.

Congelar tudo (não só a thread principal) é o que imita o Wii U: música e efeitos param juntos, porque o quadro
do AX para em `service_begin`.

### Aviso modal

`FrameLayer` + `Shortcut` registrados pela cola. `wanted()` devolve true em `CAIU_PAUSADA`; `draw()` escurece a
tela inteira (devolve true, "cobriu") e desenha uma janela central com título, texto pelo estado da biblioteca, o
endereço (`st_endereco`) e um botão. O `Shortcut`, em `CAIU_PAUSADA`, toma toda a entrada menos o Select (o
clique do touchpad continua abrindo o menu de configurações, para desligar a segunda tela ou mudar o modo), e
confirma com o mesmo botão do menu. Ao fechar, os botões apertados ficam fora do jogo até soltar
(`release_gate.h`, automático para shortcuts).

### GamePad na TV

Em `display_modes.cpp/h`, um modo provisório no molde do `g_pause_restore`:
`display_temporary_mode(int m)` guarda o modo atual em `g_temp_restore` e troca;
`display_end_temporary_mode()` volta, se ninguém escolheu outro modo nesse meio tempo;
`display_saved_mode()` passa a devolver `g_temp_restore` quando ativo. Chamados pela cola via `hostui::post`
(thread principal do host, como as outras trocas). O modo do fallback sai de uma opção da aba (padrão PiP).

Junto, vale ligar no PS5 o `WWHD_DRC_PAUSE=1` (`display_modes.h:66-69`, só ligado por padrão no Android): com o
GamePad em PiP, apertar + mostra a tela do GamePad inteira enquanto o jogo está no menu de pausa. Interage com o
`g_pause_restore`; o `display_end_temporary_mode` precisa limpar os dois.

### Controle como GamePad

Na primeira `TRANSMITINDO` da sessão, `input::set_pro_controller(false)` sem gravar `proController`
(`hostui::post`). Fica GamePad até a opção ser desligada, inclusive em `SEM_SEGUNDA_TELA` (decisão do dono:
GamePad na TV). Desligando a opção, volta ao `proController` salvo (padrão Pro Controller).

## O que mudar, arquivo por arquivo

`ps5/` é do port e pode ser editado direto pelo fluxo normal. `vendor/` só pelo
`segunda-tela/port-wwhd/aplicar.py`.

| Arquivo | Mudança |
|---|---|
| `segunda-tela/port-wwhd/segunda_tela_ps5.cpp` (vai para `ps5/src/`) | Máquina de estados; callback `mudou` (só atômicos + mutex curto + condvar); `wwhd_segunda_tela_registrar()` (lê `settings.ini`, env vence, liga a biblioteca, registra aba, layer e shortcut); `wwhd_segunda_tela_servico(Cpu*)` (pausa); `wwhd_segunda_tela_pausada()` (lido pela render). Ligar e desligar pela aba numa `std::thread` própria, nunca na render nem no callback (`st_desligar` faz `join`, até uns 300 ms). Se crescer, separar o desenho em `segunda_tela_menu.cpp` e acrescentá-lo ao CMake. |
| `ps5/src/startup.c:79` | Tirar `wwhd_segunda_tela_iniciar()` do construtor (o `settings.ini` não pode ser lido ali) e pôr `WWHD_DRC_PAUSE=1` como padrão (`set(..., 0)`, sem sobrescrever o `env.txt`). |
| `runtime/main.cpp` (aplicar.py) | No bloco `__PROSPERO__` depois de `ps5_fp_ieee();` (`:422`), chamar `wwhd_segunda_tela_registrar()`: thread principal, antes de `render::init()` (`:578`) e do primeiro quadro do overlay. |
| `runtime/interp.cpp` (aplicar.py) | Depois de `ss::service(c);` (`:1036`): `wwhd_segunda_tela_servico(c);` sob `__PROSPERO__`. |
| `runtime/gx2/gx2_core.cpp` (aplicar.py) | `render_thread_main` (`:227-250`): espera com timeout de 16 ms quando `wwhd_segunda_tela_pausada()`; no timeout, `present_paused_frame()` sob `g_exec_mutex`. |
| `runtime/gfx/vulkan/backend.cpp` / `backend.h` (aplicar.py) | `present_paused_frame()`, ao lado de `present_completed_frame_while_pipeline_pending()` (`:2668`). |
| `runtime/gfx/display_modes.cpp` / `.h` (aplicar.py) | `display_temporary_mode` / `display_end_temporary_mode`; `display_saved_mode()` respeitando o provisório. |
| `segunda-tela/port-wwhd/aplicar.py` | Hoje a idempotência é por arquivo: se o arquivo já contém `segunda_tela`, pula tudo (`aplicar.py:19-21`). `backend.cpp`, `startup.c` e `CMakeLists.txt` já contêm, então trechos novos nesses arquivos nunca seriam aplicados na árvore atual. Trocar para idempotência por trecho: `novo` já presente, pula; `velho` presente uma vez, troca; senão, erro. |
| Biblioteca (`src/segunda_tela.c`, `include/segunda_tela.h`, `PROTOCOLO.md`) | Só para o pareamento (passo 6) e o vigia de silêncio (passo 7): `st_config_t.codigo`, `TCHAU` motivo 7 "código errado", `st_aparelho()` com o nome do aparelho conectado; PING do app a cada 500 ms e o PS5 encerra a sessão com 3 s de silêncio. |

## Ordem de implementação

Cada passo termina num build que roda, e só se testa um por vez no console.

1. Mecanismo do `aplicar.py` (idempotência por trecho), sem mudar o efeito. Conferir que reaplicar na árvore
   atual não muda nada.
2. Registro em `main.cpp` + aba "Segunda tela" com "Ligar", estado, endereço e qualidade, gravando no
   `settings.ini`; ligar/desligar em tempo de execução; env `WWHD_SEGUNDA_TELA` vence. Teste: ligar pela aba,
   conectar o celular, reiniciar o jogo e ver que voltou ligada.
3. Controle como GamePad ao conectar. Teste no console: inventário e mapa aparecem no celular; o toque funciona;
   o jogo não reclama da troca de controle no meio da partida (risco abaixo).
4. Aviso modal sem pausa: layer + shortcut + "Continuar sem a segunda tela" com o modo provisório e a volta
   automática ao reconectar. Teste: fechar o app no celular, ver o aviso, escolher continuar, ver o PiP, reabrir
   o app e ver o PiP sumir.
5. Pausa de verdade: gancho no `interp.cpp`, quiesce, reapresentação na render, áudio e relógio. Teste: queda no
   meio do mar, numa cena, num carregamento e com o menu de configurações aberto; Remote Play tomando o encoder
   (`ENCODER_RETOMADO`).
6. Pareamento (biblioteca, app Android, aba).
7. Vigia de silêncio no protocolo, para a queda por Wi-Fi ser vista em 3 s fixos.

## Textos de interface (PT-BR)

Aba: **Segunda tela**

- `Ligar a segunda tela`
  ajuda: `Mostra a tela do GamePad num celular Android na mesma rede, com toque. Enquanto estiver conectada, o controle funciona como o GamePad do Wii U: inventário, mapa e menu de pausa vão para o celular.`
- `Estado: esperando o celular` / `conectando` / `conectada a Galaxy S25 Ultra` / `sem rede` / `o PS5 não liberou o codificador de vídeo (erro 0x...)` / `o PS5 pegou o codificador de volta`
- `Endereço do PS5: <IP do PS5>` + `O app acha o PS5 sozinho na rede. Se não achar, digite este endereço.`
- `Código de pareamento: 4821` + botão `Gerar outro código` + ajuda `O celular pede este código na primeira conexão.`
- `Qualidade da imagem:` `960x540 (recomendado)` / `1280x720` e `60 quadros por segundo` / `30 quadros por segundo`, com `Vale a partir da próxima conexão do celular.`
- `Sem a segunda tela, mostrar o GamePad na TV como:` `Imagem no canto` / `Imagem no canto, automática` / `Só a tela do GamePad`

Aviso (jogo pausado):

- Título: `A segunda tela desconectou`
- Aparelho saiu: `O jogo está pausado. Abra o app Segunda Tela no celular e conecte de novo ao PS5 (<IP do PS5>). O jogo continua sozinho quando a imagem voltar.`
- `ENCODER_RETOMADO`: `O PS5 precisou do codificador de vídeo para o Remote Play, uma transmissão ou uma gravação. Encerre isso e conecte o celular de novo.`
- `SEM_REDE`: `O PS5 ficou sem rede. Confira o Wi-Fi ou o cabo e conecte o celular de novo.`
- `SEM_ENCODER`: `O PS5 não liberou o codificador de vídeo (erro 0x%08X). Feche o Remote Play ou a transmissão e tente de novo.`
- `CONECTANDO`: `Conectando ao celular...`
- Botão: `Continuar sem a segunda tela`
- Rodapé: `Segure o touchpad para abrir as configurações.`

Toasts (layer, alguns segundos): `Segunda tela conectada: <nome>` e `Segunda tela: esperando o celular em <IP do PS5>`.

## Riscos

- Troca de controle no meio da partida. O port sempre jogou como Pro Controller; ligar o GamePad em tempo de
  execução existe na aba Controls, mas não há registro de teste disso no PS5. O jogo pode pedir confirmação ou
  ficar num estado estranho se a troca cair no meio de um menu. Testar logo no passo 3.
- GamePad sem toque na TV. Em `SEM_SEGUNDA_TELA` o controle segue como GamePad, e no PS5 não há ponteiro para
  tocar a imagem na TV. Se alguma tela do jogo só andar por toque, o jogador fica preso. Verificar inventário,
  mapa e as telas do Tingle; o plano B é voltar a Pro Controller no "continuar sem".
- Quiesce falhando por muito tempo (carregamento, thread de arquivo ocupada). O aviso aparece e a entrada é
  tomada, mas o jogo segue andando por baixo até conseguir parar. Logar quantas tentativas levou.
- Reapresentação pela render com o jogo parado. Caminho novo: o `present_completed_frame...` só é usado no meio
  de uma compilação. Cuidado com o encoder aberto (`end_encoder()`), comandos diferidos e o `flush_async`. A
  segunda tela não recebe quadros durante a pausa (o `gravar_segunda_tela` fica em `swap()`); ao reconectar a
  pausa acaba no `TRANSMITINDO` e os quadros voltam no quadro seguinte.
- Relógio do jogo. Sem o `set_guest_now`, alarmes vencidos disparam juntos na volta. Com ele, conferir que nada
  da HLE guardou prazo em tempo do host contando com o relógio do jogo.
- Save state ou autosave de recuperação pedidos durante a pausa ficam esperando o fim dela (o `ss::service` roda
  na mesma thread, antes do gancho). Aceitável, mas a aba Saves vai parecer travada.
- `st_desligar` bloqueia até uns 300 ms (poll de 250 ms da rede e fechamento do encoder). Na thread de render
  daria tranco; por isso vai numa thread própria. Conferir também que `st_ligar` depois de `st_desligar` zera
  tudo (nunca foi exercitado).
- Queda detectada tarde: hoje 2 a 3 s pelo `SO_SNDTIMEO`. Com o vigia do passo 7, 3 s fixos.
- Texto: a fonte do PS5 não tem "…" nem "—". Usar só Latin-1.

## Perguntas que só o dono responde

1. Na partida com a segunda tela ligada e nenhum celular ainda: o jogo espera (como o Wii U, que exige o GamePad)
   ou começa normal e só pausa depois da primeira conexão cair? O plano assume a segunda opção.
2. "Recarregar o aparelho" é bateria? Se for, o app manda o nível da bateria no protocolo e o PS5 avisa (e pausa?)
   abaixo de algum valor, como o Wii U faz com o GamePad.
3. Pareamento: precisa mesmo de código numa rede de casa? Código fixo de 4 dígitos guardado no `settings.ini`,
   com "Gerar outro código" derrubando os celulares já pareados, serve?
4. Qual modo do GamePad na TV no "continuar sem": imagem no canto fixa (padrão do plano), automática (aparece
   quando o GamePad muda muito, um menu abre) ou só a tela do GamePad?
5. Se o inventário ou o mapa precisarem de toque, o "continuar sem" pode voltar o controle para Pro Controller
   (menus na TV, sem imagem do GamePad)? Isso mexeria na decisão já tomada, por isso só se o teste do passo 3
   mostrar o problema.
6. A aba nova fica em português enquanto o resto do menu segue em inglês. Tudo bem, ou a aba segue o idioma
   escolhido do jogo?
7. O aviso deve ter também "Desligar a segunda tela", ou fica só "Continuar sem" e o resto vai pela aba?
8. Confirmar no aviso com o mesmo botão do menu do port (o A do jogo, que no layout por posição do PS5 é o
   Círculo) ou com o X, como o resto do sistema do PS5?
