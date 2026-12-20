# Encoder de hardware do PS5 com quadro arbitrário — achados

PS5 13.60. Módulos baixados decifrados pelo ftpsrv (modo SELF) em `modulos/13.60/` (binários da Sony: não versionar nem publicar).
NIDs: `ferramentas/nid.py` (SHA-1 de nome+sufixo 518D64A6…, 8 bytes LE, base64 com `+-`); exports em `ferramentas/venc-exports.txt`,
nomes confirmados em `ferramentas/venc-nomes.txt`.

## 19/12/2026 — mapa inicial

- `libSceAvcap2` (o que ps5-web-stream/PBS usam) = captura da tela. **Não é a única porta.**
- **`/system/common/lib/libSceVenc.sprx`** (`sys/internal/usermode/src/vcodec/venc`): encoder em modo usuário, fala direto com o kernel
  (`/dev/%s`, `/dev/dce`), só importa libkernel, libc, Sysmodule, SystemService. Threads `SceVencSync%u`/`SceVencAsync%u`; marca `HwHevcEncode`.
  Erros `0x80C700xx` (0x80C70000 = encoder nulo, 0x80C70011 = parâmetro inválido).
- Quem usa: `libSceAvcap2mvr` (captura + encode). Os nomes das funções aparecem em texto nela.
- Outros candidatos baixados: libSceVideoCoreInterface/ServerInterface, libSceVcodec (priv), libSceVideoRecording, libSceRemoteplay,
  ShareVideoTranscoder (.NET; é serviço de pedidos arquivo→arquivo em outro processo, não serve para quadro a quadro).

### Funções da libSceVenc (14 de 27 com nome confirmado pelo NID)

| VA | tam | nome |
|---|---|---|
| 0x5140 | 7 | sceVencQueryPreset |
| 0x5150 | 1336 | sceVencQueryPreset2 |
| 0x5690 | 448 | sceVencQueryHeader |
| 0x5850 | 550 | sceVencQueryMemorySize |
| 0x5a90 | 869 | sceVencGetHeader |
| 0x5e00 | 587 | sceVencCreateEncoder |
| 0x6050 | 142 | sceVencDeleteEncoder |
| 0x60e0 | 251 | sceVencStartEncode |
| 0x61e0 | 143 | sceVencStopEncode |
| 0x6270 | 327 | sceVencMapMemory |
| 0x63c0 | 327 | sceVencUnmapMemory |
| 0x6510 | 205 | **sceVencSetDecodedFrame** (entrada: quadro cru) |
| 0x65e0 | 434 | `2FTI1YJYNBw` sem nome — **saída**: (encoder, struct com ponteiro de buffer em +0x10), espera e copia o resultado; códigos 0x80C70202/3 = sem dado ainda [inferido] |
| 0x67a0 | 584 | sceVencGetConfig |
| 0x69f0 | 266 | sceVencSetConfig |
| 0x6b00..0x7820 | 11 × 326 | sem nome, iguais (setters/getters de campo?) — a captura não usa |

Fluxo provável: QueryPreset → QueryMemorySize → CreateEncoder → SetConfig → MapMemory (buffers dos quadros) → StartEncode →
loop { SetDecodedFrame; função 0x65e0 (pegar bitstream) } → StopEncode → UnmapMemory → DeleteEncoder. QueryHeader/GetHeader = SPS/PPS.

SetDecodedFrame(enc, frame): frame != NULL e frame[+8] != 0; converte para struct interna de 0x40 bytes (0x4330), trava enc+0x10, envia (0xc700).

Próximos passos: layout das structs (CreateEncoder, preset, frame, saída) lendo 0x4330/0x43f0/0x5e00 e como a libSceAvcap2mvr chama;
nome da função de saída; depois programa de teste em C (barras de cor 854x480 → .h264) — só com autorização do João.

## 19/12/2026, tarde — teste no console (teste/venc-teste.c, injetor/)

**Chega no hardware, mas o firmware recusa a inicialização da sessão.** Rodada a rodada:

- Payload carrega a Venc (`sceKernelLoadStartModule`). `sceKernelDlsym` por nome falha (0x80020003); resolver por NID com
  `kernel_dynlib_resolve(pid, handle, nid)` — todas conferem com os deslocamentos do módulo (base varia por processo).
- Dentro de jogo: só carrega pelo caminho do sandbox `/<sceKernelGetFsSandboxRandomWord()>/common/lib/libSceVenc.sprx`, com a raiz
  original do processo (com raiz trocada dá `load_prx` 0x63).

### Structs (confirmadas na prática)

- **Preset (0x38)**: `+0 size; +8 codec (1=H.264, 2=HEVC, 3=VP9 — corrigido em 19/12 à noite: o "HEVC" do primeiro teste era VP9); +0xc largura; +0x10 altura; +0x14 bits (8/10); +0x18 taxa (2997/5994);
  +0x1c 100; +0x20 3; +0x24 0; +0x28 u64 1; +0x30 0`. (Ghidra decompilou errado o +0x18..+0x24 na captura; a desmontagem confirma.)
  Resoluções aceitas (com +0x1c=100): 480x270 (só 29,97), 640x360, 960x540, 1280x720, 1920x1080, 2560x1440, 3840x2160. **854x480 não.**
- **Config (0x68)**: `size; sub[12]`; sub[0] 0x38 (espelha o preset), sub[1] 0x10 (perfil 0x4d, nível 0x20), sub[2] 0x20
  (+8 0x100 = alinhamento do pitch; +0xc/+0x10 0x7a/0x6e SDR ou 0x90/0x78 HDR; +0x14 tamanho do bitstream). O QueryPreset já preenche tudo.
- **Início (StartEncode e 3º arg do QueryPreset)**: `{0x20, p1, p2, p3}`; p1 tamanho 0x18 (H.264) / 0x10 (HEVC); p2 e p3 0x10.
- **Memória**: `{0x20, a, b, c}`; a = `{0x18, tam, end}` (≥ 0x20000), b/c = `{0x20, tam, end, u8 flag}`. Tamanhos pelo QueryMemorySize
  (payload: a 169472, b 3,6 MB, c 2,8 MB; dentro de jogo: a 262272, b 10,3 MB, c 9,6 MB — o caminho de app é fixo e maior).
- **Região (MapMemory e quadro)**: `{0x20, tamanho, endereço, u8 1}`.
- **Quadro (SetDecodedFrame)**: `{0x20, região*, largura, pitch, altura, 0}`; pitch = largura alinhada a 256 (ou 64).
- **Saída (0x65e0, NID 2FTI1YJYNBw)**: `{0x28, status, stream*, info*, extra*}`; stream = `{0x18, tamanho, endereço}`; info = `{0x50, u8 válido,
  ..., +0x18 pic(0x30: +0xc tipo de quadro), +0x30 pic2(0x10)}`. 0x80C70101 = ainda sem dado (a captura dorme 16 ms); 0x80C70200 = ok com flag.
- **Cabeçalho (QueryHeader)**: `{0x118: size, sps[0x80], sps_len, pps[0x80], pps_len}` com start code. Funciona: SPS 31 B, PPS 8 B.

### Dispositivo `/dev/uvd_enc`

- Payload comum: `open` dá EPERM. Com a identidade (authid/caps/attrs) do **SceAvCapture** (authid 0x4800000000000015) abre;
  a do SceVideoCore2K não. **Processo de jogo abre direto** (authid 0x4400001084c2052d), sem trocar nada.
- Sequência de ioctls (espião na GOT da Venc, `ioctl` em base+0xa4f38): 0x4008830b (versão 0x07000000 + 0x0c000200) ok →
  0x800c8312 ok → 0x8288831e (sessão: registra b e c, com VirtualQuery prot 0x33 tipo 0xc) ok → **0x80188320 (primeiro IB, op
  initialize) = errno 5200 (0x1450)**; kernel loga `[vcn:A000:1612] error:` e `[SCECODECKMD@F0B21667: 0]`.
- O IB é um pacote de encoder VCN da AMD (formato do Mesa radeon_vcn_enc): session_info (id aleatório do /dev/urandom, versão 0xb,
  contexto em c), task_info, initialize (0x08000001), session_init (H.264, 77, 32, 1280x720), e pacotes 0xb/0x9/0xa com endereços em b e c.
- Erros do driver que a Venc já conhece: 0x13a8/0x13a9 (ocupado, re-tenta), 0x13ed. 5200 não está na lista.

### Descartado como causa do 5200

identidade (payload com SceAvCapture e processo de jogo nativo), categoria do app (payload 0xffffffff, jogo 0), contexto de GPU
(dentro do jogo), tipo de memória (physhm tipo 12 como a captura, e memória direta tipo 12 com prot 0x33), codec (H.264 e HEVC),
resolução/taxa (480x270@29,97 até 1280x720@59,94).

### Causa do 5200: cota do VCN (vcn_budget) — RESOLVIDO 19/12

Sem jogo aberto deu o mesmo 5200, então não era o gravador do sistema. Com o texto do kernel 13.60
(RVA 0 = base do texto; dados = texto + 0xCC0000):

- `[vcn:A000:1612]` sai de **texto+0x806d70** (checagem de cota). O chamador do envio (texto+0x5862f9, `SCECODECKMD@F0B2` linha 0x683 = 1667)
  devolve **0x1450 = 5200** quando ela falha.
- Instância da cota = `softc(uvd_enc) + 0xc6f60`; softc = `cdev->si_drv1` (cdev+0xa8; si_name em cdev+0xe0); o cdev do uvd_enc fica no
  global **texto+0x3535dd8** (gravado pelo make_dev em texto+0x4957c8; uvd_dec em +0x3535dd0, uvd_bgt em +0x3535de0).
- Campos: +0 modo, +4 reler a chave 0x78022200 (registro, chave DEVENV de devkit) a cada checagem; se a leitura falha, modo = 1.
  Modo 0 = sem checagem; 2 = deixa passar calado; 1 = exige vaga. +0x20: 20 vagas de 0x300 (+0 id0, +4 id1, +8 id da cota ≤ 0xff,
  +0xc flag); +0x4590: 40 processos registrados de 0x88; +0x3c28: nº de aberturas do uvd_bgt.
- Lido no console (teste/sonda-cota.c, só leitura): modo 1, reler 1, **todas as vagas e processos vazios** → ninguém pode codificar sem
  reserva. As vagas são criadas pelo sistema pelo **`/dev/uvd_bgt`** (0600; ioctl texto+0x805340; cmds 0x9b508328..0x9b50832d e
  0xdb50832b/0xdb50832e, struct de 0x1b50 bytes). Ganchos de ciclo de vida (texto+0x9a27d0.. via trampolins 0x267a50..) limpam na
  saída/suspensão do processo.

**Contorno de teste (funciona):** durante a vida do encoder, gravar 0 no qword `cota+0` (modo 0, não reler) e restaurar o valor
original no fim (`cota_desligar/cota_restaurar` no venc-teste.c; config.txt 8º campo `cota`, padrão 1).

### PRIMEIRO VÍDEO — 19/12/2026 12:47

Payload sem jogo aberto, identidade do SceAvCapture, memória physhm, cota em modo 0 durante o teste:
- H.264 Main **1280x720**, 120 quadros, 22.792 bytes (I a cada 30 quadros, ~600 B; P ~80-120 B) — barras de cor + quadrado andando, conferido no ffprobe/ffmpeg.
- H.264 Main **960x540**, 120 quadros, 19.204 bytes (alvo do GamePad).
- HEVC 1920x1080: codifica (97 KB), mas QueryHeader dá 0x80C7000F (struct de cabeçalho do HEVC é outra, com VPS) e a saída não começa com
  start code → pendente.
Arquivos em `teste/saida/124701/` (com .mp4), `124814/`, `124828/`.

### Latência por quadro (SetDecodedFrame → saída pronta; consulta a cada 200 µs)

| onde | resolução | mín | mediana | média | p95 | máx |
|---|---|---|---|---|---|---|
| payload, sem jogo | 960x540 H.264 | 0,93 ms | 0,97 ms | 0,98 ms | 1,02 ms | 1,07 ms |
| payload, sem jogo | 1920x1080 H.264 | 2,69 ms | 2,75 ms | 2,76 ms | 2,80 ms | 2,88 ms |
| dentro do Wind Waker aberto (pid 134) | 960x540 H.264 | 0,85 ms | 0,89 ms | 2,52 ms | 6,47 ms | 6,82 ms |

Dentro do jogo: CreateEncoder ok com a cota desligada, 300 quadros válidos, jogo seguiu vivo. Os picos de ~6 ms são provavelmente
disputa de CPU (o teste roda numa thread do jogo sequestrada). Atenção: o espião de ioctl com dump por quadro inflava para 44 ms —
agora ele se cala depois do CreateEncoder.

### Pendências

- Reservar vaga de verdade pelo `/dev/uvd_bgt` (sem mexer no modo) — convive com a cota do sistema; precisa da struct de 0x1b50.
- HEVC: cabeçalho (VPS/SPS/PPS) e formato da saída.
- Entrada real: quadro vindo da GPU (NV12) em vez de barras desenhadas na CPU.

### Ferramentas

- `teste/venc-teste.c` (+Makefile): payload; `teste/rodar.sh` (como payload) e `teste/rodar-no-jogo.sh` (injetado no jogo aberto).
  config.txt: `codec largura altura quadros taxa forcar physhm cota id_cota arbitro`.
- `injetor/main.c`: roda um ELF dentro de outro processo via `elfldr_exec` (elfldr.c/pt.c do ps5-payload-dev, GPL-3.0, copiados de
  ~/zhithemes na VM). A thread do jogo é sequestrada durante o teste e volta depois; o jogo seguiu vivo em todas as rodadas.
  Às vezes o `pt_mmap` remoto falha (ENOSYS) — repetir.
- `ferramentas/desmontar.sh` (VM): desmonta trecho de um módulo pelo VA (llvm-mc-18).
- Vazamento: quando o CreateEncoder falha, a Venc não fecha o fd do `/dev/uvd_enc` (sobe 4 por rodada no jogo; some ao fechar o jogo).

## 19/12/2026 — decisões do João sobre a segunda tela

- **Tudo dentro do jogo**, sem payload externo: encoder no processo do port, configuração e emparelhamento no menu do próprio port
  (o mesmo do FPS).
- Queda da segunda tela (app, rede, bateria, encoder) = comportamento de Wii U: o jogo pausa e pede para reconectar/carregar.
  Sugestão minha (a confirmar): oferecer também "continuar sem a segunda tela" (aqui o controle é o DualSense e o port já mostra a
  imagem do GamePad na TV).
- Consequência: o jogo não tem acesso ao kernel → o contorno da cota (modo 0) não serve no produto; a vaga tem que vir do sistema.

### Pista do caminho oficial da vaga

- A reserva no kernel (`/dev/uvd_bgt`) é feita pela **libSceVcodec** (system/priv): `exp_d51Z1atJ9Bw(pid, x)` monta
  `{appid (sceKernelGetAppInfo), pid, x}` e chama 0x9b508328; demais exports usam 0x9b508329..2d, 0xdb50832b/2e. Só processo de
  sistema abre o uvd_bgt.
- Quem decide é o **ResourceArbitrator** do sistema (Sce.Vsh.ResourceArbitrator.dll, .NET, no ShellUI): tem
  `SCE_RESOURCE_ARBITRATOR_FEATURE_ID_MANUAL_ENCODE`, "ManualEncode", "VCN_MEM", estado `RUNNING_ENCODER_ONLY`. Cliente:
  `libSceResourceArbitrator.sprx` (IPC "SceArbitratorIpc", 14 exports sem nome; a captura usa só `fBX+DBOwNis`, que devolve uma
  lista de 32 inteiros).
- ~~Próximo: decompilar o .dll (.NET) e o cliente para ver se um app comum pode pedir MANUAL_ENCODE e se isso cria a vaga para o pid.~~
  Feito, ver abaixo.

### CAMINHO OFICIAL FUNCIONA — 19/12/2026 13:20 (Wind Waker, pid 134, sem nenhuma escrita no kernel)

Sequência, toda em userland, dentro do processo do jogo e com a credencial do próprio jogo:

1. Carregar `libSceResourceArbitrator.sprx` e `libSceVenc.sprx` pelo caminho do sandbox (`/<palavra>/common/lib/...`).
   O module_start do árbitro já conecta o IPC e sobe a thread "SceResourceArbitratorWorker".
2. `kJvjeet+f9I(120, cb, ud)` = SetCallback; `CYjfezkWcaE(120, "RUNNING", 0, getpid())` = ChangeState.
3. O árbitro responde no callback `cb(recurso, tipo, dados)`: tipo 1 (RESULT), `dados[0] == 1` e `cT1vA0DTMcs(dados, "RUNNING")`
   = concedido. `dados+8` = ud; estados em `dados+0x18`, 0x20 cada, contagem em `dados+4` (máx. 5). Tipo 2 (REQUEST) = o sistema
   pede o recurso de volta (tem que obedecer: STOP).
4. O sistema (ShellUI, via libSceVcodec/uvd_bgt) cria a vaga no kernel **em nome do jogo**: `{appid 0x8018, pid 134, cota 0x78}`.
5. Preset da Venc com **`+0x24 = 120`** (o campo "cota" que eu chamava de "opcao" e ia zerado). Ele vira config1+0x24 → interno
   +0x8c → sessão +0x190 → envio `0x80188320` arg+0x10 → o kernel acha a vaga.
6. CreateEncoder, 300 quadros 960x540 (H.264 Main, válido no ffprobe), mediana 0,89 ms, p95 0,94 ms, máx 1,0 ms.
7. DeleteEncoder; `ChangeState(120, "STOP")`; `LqmYZGB-UEQ(120)` = ClearCallback. A vaga some.

- O jogo abre `/dev/uvd_enc` com a própria credencial (authid 0x4400001084c2052d), sem troca de identidade.
- Números dos recursos (constantes do assembly .NET): MANUAL_ENCODE 120, SYSTEM_VIDEO_RECORDING_2K 110, _4K 130, REMOTE_PLAY_SERVER
  180, SCREEN_SHARE 165, BROADCAST_2K 200, VIDEO_COMPOSER 150 etc. O número do recurso é o id da vaga de cota (orçamento "vcn 20").
- Efeito colateral: o árbitro **para a gravação de fundo do sistema** (110, prio 10) para dar o VCN ao 120 (prio 1), com
  `Confirm[forced OK]` (sem diálogo). Enquanto seguramos o 120 o sistema tenta voltar com o 110 e é negado; ao devolver, o 110
  volta sozinho (vaga 12 de novo, conferido com a sonda).
- **Nomes das exports do cliente** (achados por força bruta de NID, 19/12; script em ferramentas/nidbusca.py): `sceResourceArbitrator` +
  SetCallback (kJvjeet+f9I), ClearCallback (LqmYZGB-UEQ), ChangeState (CYjfezkWcaE), IsExecutable (3iZXcGeRgJk), HeartBeat
  (jzKwHzhEBIQ), SetConfirmDialogResult (TYiIrKTzQ8s), GetBlockingFeatureIdList (ru9qkt9UCLQ), GetFeatureIdList (fBX+DBOwNis),
  PostTelemetry (GmaE0Ew4h4s), SendDebugFunction (mtLIcm9hwFM). Sem nome ainda: cT1vA0DTMcs (estado contido nos dados do evento:
  trivial, reimplementar), OM6SXhDZdiU, rMJnXXj6GIo, 3xRoVp7fPPY. Com os nomes, o app importa/`sceKernelDlsym` normalmente.
- A saída da Venc (`2FTI1YJYNBw`) é **`sceVencGetCoded`** (força bruta, 19/12). Com isso toda a API usada tem nome: o port importa
  em tempo de link (stub com soname libSceVenc.prx), sem kernel. (`sceKernelDlsym` por nome falha nesses módulos: 0x80020003.)
- Log do árbitro no klog: `[ResArbitrator]` (Enqueue, GetExecutable, Kicking Apps, Dump das apps em execução).
- Teste: `rodar-no-jogo.sh 1 960 540 300 5994 0 0 0 120 120` (config.txt: `codec w h quadros taxa forcar physhm cota id_cota
  arbitro`; `cota 0` = não mexe no kernel). Saída em `teste/saida/jogo-132030`.
- O que ainda não é do produto: a injeção (o código vai morar no port) e a troca de raiz só para gravar em /data.

## SEGUNDA TELA DENTRO DO JOGO FUNCIONA — 19/12/2026 14:40

Biblioteca `segunda-tela/` integrada ao port do Wind Waker HD (v1.1.0, PPSA99306) por `segunda-tela/port-wwhd/aplicar.py`,
sem injeção e sem escrita no kernel: o próprio eboot carrega a libSceResourceArbitrator e a libSceVenc
(sceKernelLoadStartModule no caminho do sandbox; um título não as recebe na partida, e chamar a importação antes de
carregar derruba o processo com exit 0x8b/SIGSYS), pede o MANUAL_ENCODE 120 e codifica a tela do GamePad.
Teste com o cliente do Mac: 584 quadros H.264 960x540 em 20 s (30 fps, o ritmo do jogo), ~2,5 Mbit/s;
por quadro conversão RGBA->NV12 1,24 ms + codificação 0,98 ms + envio 0,05 ms; árbitro concede em 130-830 ms.

**Rede de um título (medido no port, uid 1, sem injeção):** bind em porta de número FIXO dá EACCES (TCP e UDP, 9300,
9301; com ou sem sceNetInit; por socket() ou sceNetSocket/sceNetBind = 0x8041010d). Porta 0 (efêmera) + listen
funciona; broadcast e unicast UDP saem; connect de saída funciona. Daí o desenho: TCP efêmero + ANUNCIO por broadcast
UDP 9300 (PROTOCOLO.md). Armadilha: o elfldr (injetor) zera o uid do alvo e não restaurava; um processo injetado
fica root e o bind fixo passa a funcionar, o que mascarou o problema. O injetor agora restaura o uid.

Captura no renderer: composição do DRC em 960x540 num buffer de leitura, entregue quando a fence do quadro sinaliza;
4 buffers; a biblioteca tira o quadro da vaga antes de converter (sem isso caía para 15 fps).

## SEGUNDA TELA NO CELULAR DE VERDADE: GAMEPAD, SOM E ATRASO — 19/12/2026 15:00–15:40

- App Android (S25 Ultra, c2.qti.avc.decoder) acha o PS5 pelo anúncio e mostra o GamePad a 30 fps. Prova: tela «ITENS»
  (□/△/R1, Salvar/Opções) só existe no GamePad.
- DualSense no modo GamePad: o port nunca ligou o gancho de controller_ps5.cpp (site_02618094 sem chamador). Correção:
  ler o modo do jogo em [0x101F5088]+0x1D0 (0 Pro, 1/2 GamePad, 3 seleção) a cada quadro e seguir com
  input::set_pro_controller. Log: "o jogo trocou o controle: modo 3 -> 1".
- Som do GamePad: o AX do port calcula a mixagem DRC sempre (hle/ax.cpp output_frame, drc_lr 48 kHz estéreo) e só a toca
  no Off-TV. Medido: 67–100% do tempo com som (o GamePad espelha o jogo). Vai ao celular como AUDIO (tipo 9) em PCM.
- Atraso medido (app com acerto de relógio pelo PING do PS5 + OnFrameRendered): 74 ms de ponta a ponta =
  33 ms esperando a GPU no PS5 (entrega só no swap seguinte) + 2,3 ms conversão/codificação + ~1,5 ms rede +
  36 ms no decodificador Qualcomm (segura um quadro sem as chaves vendor.qti-ext-dec-low-latency/picture-order; o
  FEATURE_LowLatency padrão não é anunciado; o SPS da Venc já tem max_num_reorder_frames 0) + tela.
  A tela do S25 estava a 30 Hz (adaptativa); o app agora pede o modo de 120 Hz.
- Conferir a fence a cada draw (não só no swap): espera da GPU 33 → 20–26 ms; a GPU já terminou no 1º draw do quadro
  seguinte (o jogo só começa a desenhar ~20 ms depois do swap). Próximo: um marcador escrito pela GPU depois da cópia
  (vkCmdFillBuffer num buffer mapeado) lido por outra thread, sem tocar na fence do slot.
- Envio da máquina de build para casa lento (gargalo no caminho entre os provedores): rsync -z com delta resolve
  (eboot de 77 MB em 8 s).
- 15:49 medido no S25 com o app novo (chaves vendor + 120 Hz) e a entrega a cada draw: total 29 ms de média
  (p95 35), era 74. dec 36 → 4 ms. ps5+rede 25 ms = ainda a espera até o 1º draw do quadro seguinte.
  Build seguinte (3f65379c…): marcador escrito pela GPU depois da cópia (vkCmdCopyBuffer de um anel de 256 valores
  num buffer mapeado; vkCmdFillBuffer não está no loader) e thread própria que o lê; a fence do slot continua só no
  render. Esperado: ps5+rede ≈ tempo de GPU do quadro + 2,3 ms.
- 17:10 medido no S25 com o marcador da GPU (3f65379c…): total 14 ms de média (p95 16–17, era 29 e antes 74).
  ps5+rede 11 ms = 6,5 ms de GPU do próprio quadro + 2,1 conversão/codificação + ~2,5 rede; dec 3,7; tela 3,4.
  150/150 quadros entregues pelo marcador. O que sobra no PS5 é o tempo de GPU do quadro: não há mais espera.
- 18:20 fechamento: código limpo (sem diagnóstico; draw.cpp de volta ao original; resumo no klog 1x/min), revisão
  independente nos dois lados (Opus xhigh) e correções:
  PS5 — envio interrompido antes do 1º byte não quebra a conexão (o TCHAU 3/1 chega); escuta quebrada reabre em vez de
  girar; leitura com prazo de 3 s por mensagem e atenta ao st_desligar; falhas só zeram com VIDEO enviado; st_desligar
  concorrente espera; o port não religa depois de sair; marcador sem valor não acorda a thread e não é recriado.
  App — teto real do atraso do som (fila + AudioTrack, 40 ms) e AudioTrack recriado em erro; decodificador com plano B
  (sem ajustes → outro decodificador → aviso) e fechado fora da thread principal; WifiLock LOW_LATENCY; TCHAU com
  shutdownOutput; hora do PING na escrita; premissa do picture-order escrita.
  Ativação: settings.ini secondScreen=1 (aba «Segunda tela»); env.txt sem WWHD_SEGUNDA_TELA e sem WWHD_GYRO_LOG.
  Build c83fd3ed… no PS5; duas sessões seguidas com o cliente do Mac abrem e devolvem o encoder.

## 19/12/2026 noite — H.265 de verdade (revisão estática da Venc, por agente)

- Codec 1 = H.264, **2 = HEVC**, 3 = VP9. O teste "codec 3 1920x1080" do primeiro vídeo era VP9 (bytes `82 49 83 42`
  = quadro-chave VP9; os 5 primeiros quadros em IVF decodificam no ffmpeg).
- QueryHeader exige o tamanho exato por codec (0x574b–0x576e): H.264 0x118, VP9 8, HEVC 0x1a0
  (`size; vps[0x80]; vps_len; sps[0x80]; sps_len; pps[0x80]; pps_len`), cada um com código de início. Outro tamanho:
  0x80C7000F. Os cabeçalhos são modelos fixos da Venc (por largura, taxa, bits e modo).
- Início p1: H.264 só 0x18; HEVC de 0x18 a 0x28 (o QueryPreset preenche). Saída do GetCoded igual entre os codecs;
  bitstream no byte 0, Annex B; VPS/SPS/PPS dentro dos quadros I (forte, a confirmar com HEVC real).
- preset+0x1c não é escala: é o **modo de uso** (100 padrão; 300/500/800 baixa latência com intra-refresh e sem I
  periódico; 600 = Main10 em HEVC).
- Taxa de bits padrão no modo 100 = teto do nível ÷ 4 (pico 2×): H.264 540p/720p nível 3.2 → 5 Mbit/s; HEVC no mesmo
  tamanho tem nível mais baixo (540p60 3.1 → 2,5; 720p60 4.0 → 3). Muda por sceVencGetConfig/SetConfig
  (`{0x60, sub[11]}`, taxa no sub[2] `{0x20, alvo, pico, media, 51, 51, ...}`; SetConfig(encoder, params) em 0x69f0).
  Ainda não provado no hardware: a segunda tela registra o que lê e, no H.265, sobe o alvo para 5 Mbit/s.
- Material só na VM (`~/hevc-tmp`), nada versionado.


## 19/12/2026 noite — 720p H.265 aprovado, modo 300, lançamento, desconexão e caixa do sistema

- **H.265 720p, modo 100 (S25, c2.qti.hevc.decoder):** 16–17 ms de média, p95 25–30 (quadro-chave a cada 15 quadros,
  ~59 KB contra ~18 KB do P), 30 fps sem perda; conversão 2,1 ms, codificação 1,45 ms. O João aprovou como produto.
  Alvo do HEVC subido de 3 para 5 Mbit/s por SetConfig (provado no hardware: GetConfig devolve o novo valor).
- **Modo de uso 300 (baixa latência):** 13,6–15,5 ms de média, p95 15–17; primeiro quadro chega. NÃO adotado: sem
  quadro-chave periódico e sem pedido de IDR, um decodificador que reinicia no celular fica sem imagem até reconectar.
  Fica como env de depuração (WWHD_SEGUNDA_TELA_VENC). Pré-requisito para adotar: mensagem de pedido de IDR.
- **Lançamento "pronto":** valores fixos no startup.c (set(...,0), env.txt de depuração ainda vence), menu do overlay
  escondido (todas as abas) e atalho do touchpad sem menu vazio; jogo a **30 fps** (WWHD_INTERP=0; 60 fps não é escolha
  do João); a segunda tela segue o fps do jogo.
- **Desconexão como no Wii U:** VPADRead devolvendo -2 (VPAD_READ_ERR_NO_CONTROLLER) faz o WWHD chamar
  ErrEulaAppearError com o código 1650101 (165-0101, módulo 165 = VPAD), tipo 0, lr 020335DC; o jogo ignora a
  confirmação e só chama ErrEulaDisappearError quando o VPAD volta. A troca de modo (02618094) não pega com o erro na
  tela.
- **Troca de controle do jogo (02618094, this, modo):** modo 1/2 grava +0x1D0 direto; modo 0 só passa se o pad do
  canal 0 tiver tipo 31 (URCC, Pro Controller) — sem um conectado devolve falha e as opções do jogo pedem para conectar
  um. Por isso, com a segunda tela ligada, o padscore reporta o Pro Controller sempre conectado (parado no papel de
  GamePad). "Jogar sem a segunda tela": o GamePad volta (o jogo fecha o erro), o DualSense vira Pro Controller e
  02618094(0) pega na 1ª chamada.
- **Caixa de mensagem do sistema (13.60):** num app de PS5 vale a **libSceMsgDialog.native.sprx** (módulo
  libSceMsgDialog, biblioteca libSceMsgDialog.native); a libSceMsgDialog.sprx é a de jogo de PS4 e o carregador recusa
  ("ABIVERSION mismatch"). sceKernelDlsym no processo do jogo dá 0x80020003 (barrado): importação direta, com o
  ps5-native-tool ensinado a importar "<módulo>.native" (stub com soname libSceMsgDialog.native.prx). Antes:
  sceCommonDialogInitialize (=0; 0x80B80002 já iniciado). Param base 0x30 com magic 0xC0D1A109 + endereço do próprio
  param; param 0x88; mensagem 0x30; TwoButtons (9) com rótulos < 64 bytes; "" passa mas aparece como **botão em
  branco**. Resultado: (0, botão 1) no botão, (1, 0) no voltar. UpdateStatus a cada quadro é obrigatório; Terminate
  sempre (senão outro diálogo comum dá BUSY). Enums e erros vieram do servidor de diálogos NPXS40093 (material só local,
  não versionar).
- **Notificação do sistema:** sceKernelSendNotificationRequest(0, {char[45]; char texto[3075]}, 3120, 0) funciona do
  jogo (toast aparece), sem linha "[notification] Post" no klog.
- Pendências futuras do João: caixa mais informativa, QR Code do app, pareamento automático; botão em branco em aberto.

## 19/12/2026 madrugada — o GamePad é o celular: controle, giroscópio e vibração

- **Separação dos controles (aprovada pelo João):** o DualSense é sempre o Pro Controller (KPAD); o GamePad (VPAD) é o
  celular: imagem, toque, e os botões e analógicos do controle pareado nele (GameSir G8+ no modo Android, LED amarelo;
  no modo G-Touch ele aparece como tela de toque, GameSir-G8+_G, e não serve). Mensagem CONTROLE (10). O modo é escolha
  do jogador (opções ou seleção do jogo); o celular conectar não troca mais o modo. O − (Select) do GamePad funciona
  pelo GameSir; o touchpad do DualSense virou o − do Pro Controller (trecho 17), sem efeito nenhum no WWHD.
- **Atraso de entrada** (aperto no GameSir → chegada no PS5, sem o Bluetooth do controle ao celular nem a espera do
  VPADRead): 9,5 ms de média (p95 15) com o despacho padrão do Android; **4,2 ms (p95 6,5)** com
  `requestUnbufferedDispatch(SOURCE_CLASS_JOYSTICK)`: o celular caiu de 7,5 para 1,7 ms, a rede fica em ~2,5 ms. O João
  não percebe atraso nenhum.
- **Giroscópio:** MOVIMENTO (11), giro + acelerômetro do celular a 200 Hz, eixos da tela pela rotação do display. No
  PS5 entra no módulo motion do port como mais um controle (`controller_sample`); no modo GamePad só ele move o GamePad,
  fora dele só o DualSense (trecho 18, `wwhd_segunda_tela_movimento_bloqueado`). Funcionou na primeira; o João aprovou.
- **Vibração:** VPADControlMotor/VPADStopMotor → `st_vibrar` → VIBRAR (12), acordando a thread da rede por um pipe
  (funciona no processo do jogo). No celular o padrão de bits vira intensidade em janelas de 4 bits (33 ms). A confirmar: no
  primeiro teste o klog não mostrou nenhum pedido de vibração do jogo.
- **Pedido de quadro-chave (IDR) na Venc 13.60 — achado por agente (estático) e provado no hardware:** as 11 funções
  sem nome em 0x6b00..0x7820 são SetConfig de um sub-bloco cada; sub[1] = sceVencSetPictureConfig
  `{u64 0x10; u32 tipo; u32 modo}`. `tipo` 1 (modo 0) faz o PRÓXIMO quadro sair intra e vale um quadro só (enc+0x3b4,
  zerado depois do SetDecodedFrame). No hardware, H.265 modo 300: SetConfig = 0, e o quadro seguinte saiu IDR
  (NAL 20, IDR_N_LP) em 5 de 5 pedidos, 18–38 KB. Mensagem PEDIR_CHAVE (13) do celular quando o decodificador perde a
  sequência; `st_pedir_chave()` na API; `WWHD_SEGUNDA_TELA_TESTE_CHAVE=s` pede um a cada s segundos (depuração).
- **Modo 300 adotado no lançamento** (WWHD_SEGUNDA_TELA_VENC=300 no startup.c): vídeo 14,8 ms de média, p95 15,5
  (o modo 100 tinha p95 25–30 pelo quadro-chave a cada 15 quadros). Material da RE só em scratchpad/venc-idr e na VM
  em ~/hevc-tmp/idr, nada versionado.
- **Vibração no controle:** o GameSir G8+ no modo Android não expõe motor ao Android (classes KEYBOARD | GAMEPAD |
  JOYSTICK, sem VIBRATOR): a vibração do GamePad vai para o motor do celular.
- **Vibração não chegava (corrigido 20/12 00:03):** o PS5 mandava (29 pedidos numa sessão de luta), mas o `Leitor` do
  app só conhecia os tipos 1..9 e pulava o VIBRAR (12) como desconhecido. Agora 1..13, com teste. No modo de PS4 o
  GameSir aparece como DualShock 4 (054c:05c4) com motor (classe VIBRATOR): a vibração vai para o controle em uso, o
  celular só de reserva. Nesse modo os analógicos param em 128/255 (+0,4% para a direita e para baixo) e o driver não
  declara zona morta: o app aplica 3% de mínimo.

## 20/12/2026 — revisão independente

- O pedido de quadro-chave se repete: o app pede a cada quadro jogado fora até a chave chegar (no máximo 5 por segundo),
  e o PS5 não descarta pedido nenhum (o flag junta os que chegam entre dois quadros).
- O modo 300 só para quem pede chave: o app marca o bit 8 do campo codecs do OLA, e o PS5 só usa a baixa latência com
  ele e em H.265. App antigo ou H.264: modo 100, com quadro-chave periódico.
- Se o `st_ligar` falhar, o DualSense segue o modo do jogo (GamePad ou Pro Controller), como no port sem a segunda tela.
- A vibração não vai para um controle que já desligou (o app confere se o sistema ainda o tem).

## 20/12/2026 — H.265 em 10 bits (Main10): testado, lançamento fica em 8 bits

- Ligar: profundidade 10 no preset (+0x14). Nenhum modo de uso faz Main10 sozinho (o 600 não é 10 bits).
- O par de formato do bloco que o QueryPreset preenche tem de ser o de 10 bits nas duas posições; com qualquer metade
  do par de 8 bits, o QueryMemorySize recusa com 0x80C70006.
- A entrada é P010 (amostra de 16 bits, os 10 de cima valem), e o `pitch` do quadro é **em pixels**, não em bytes:
  com o passo em bytes, 0x80C70011 no primeiro quadro.
- O SPS de 10 bits é um modelo fixo que anuncia HDR (BT.2020, PQ, perfil 2): o celular liga o HDR e a imagem SDR
  estoura. `src/st_vui.c` reescreve a descrição de cor do VUI para BT.709 (1, 1, 1) no cabeçalho guardado e nos
  quadros-chave; conferido no Mac com o SPS real (só os 24 bits da cor mudam).
- Medido com o S25 Ultra: atraso 13,5 ms de média contra 12,8 em 8 bits; memória 31552 KiB contra 21632. Na mesma
  cena, cor e saturação das capturas iguais às de 8 bits (0,637 contra 0,639); sem ganho visível. Decisão do João:
  **lançamento em 8 bits**. Os ajustes de teste `WWHD_SEGUNDA_TELA_BITS`, `_TAXA` (alvo em bit/s) e `_QP` (o primeiro
  QP do controle de taxa, 35 de fábrica) ficam na cola só para depuração.

## 20/12/2026 — taxa de bits e QP: teste A/B na mesma sessão

- `WWHD_SEGUNDA_TELA_TESTE_QP=s` alterna, a cada s segundos, o QP de `_QP` e o de fábrica no encoder aberto e registra
  cada fase (kbit/s, KiB por quadro, tempo de codificar).
- Com alvo de 10 Mbit/s, cena quase parada, 8 s por fase: tirando a primeira, as fases de QP 25 e 35 saem iguais
  (1,4 a 1,8 Mbit/s nas duas) e as capturas não se distinguem. O `_QP` é o QP máximo do quadro-chave: só pesa no
  primeiro quadro, que é chave.
- A Venc no modo 300 usa ~1,5 Mbit/s de um alvo de 10: a taxa não é o limite da qualidade, e subir o alvo não muda a
  imagem. O que decide é a escolha de QP do próprio controle de taxa; achar esse ajuste pede mais RE.

## 20/12/2026 — onde está o limite da qualidade

- O bloco de taxa (sub[2]), com a ajuda do mapa público do ProsperoSunshine (docs/re/encoder-options.md): +0x10 são
  os bits por quadro (pico x 1001 / (fps x 1000)), não uma "média"; gravávamos o alvo ali. Agora segue o pico na
  proporção da própria Venc (333666 com pico de 10 Mbit/s). +0x14/+0x18 são QPs máximos: 35 no quadro-chave (modo
  300) e 51 nos demais.
- A/B com troca a cada 2 s (`WWHD_SEGUNDA_TELA_QP_P` + `_TESTE_QP`): teto 30 nos demais quadros, taxa x0,93; teto 20,
  x1,13. Quase nada: o teto não chega a apertar.
- Por quê: lendo o QP das fatias de 25 s gravados no Mac em modo 300 (`ver-segunda-tela.py --h265 --pede-chave`,
  leitor de slice header próprio), os quadros P saem com QP mediano 17 (p90 21); só o primeiro quadro-chave bate no
  teto 35. O encoder já trabalha com qualidade alta e sobra taxa: a compressão não é o gargalo.
- O que limita a imagem é antes do encoder: a resolução de 1280x720 esticada no celular e a redução do quadro do jogo
  por vizinho mais próximo em st_cor.c (joga fora 3 de cada 4 pixels, serrilha as bordas).
- Correção: o caminho do jogo não usa o vizinho mais próximo. A GPU já compõe o GamePad no tamanho do vídeo com filtro
  linear (record_segunda_tela), e o conversor recebe o quadro pronto.

## 20/12/2026 — vídeo em 1080p (`WWHD_SEGUNDA_TELA_VIDEO=LxA`, só depuração)

- Modo 100: funciona. Atraso total de 19 a 21 ms de média no S25 (720p no modo 300: 12,8), ~6,9 Mbit/s com o som.
- Modos 300 e 500 (baixa latência): o encoder abre, mas o primeiro quadro falha com 0x80C78000, erro que a Venc devolve
  quando a submissão ao hardware falha, depois da validação da própria biblioteca. Plano de cor numa altura alinhada a
  16 (1088) não muda nada; 1920x1088 nem passa da lista de tamanhos da biblioteca (360p, 540p, 720p, 1080p).
- Os modos são usos de apps do sistema (100, 200, 300, 400, 500/700 e 800 apontam cada um para um NPXS); 300 e 800
  ligam um ajuste de baixa latência que o 500 não liga, mas o 500 também falha em 1080p.
- Quem faz 1080p/4K em baixa latência é o serviço de captura do sistema (libSceAvcap2, usado pelos projetos de
  stream). Ler como ele configura a Venc é o caminho para achar a receita sem tentativa.
- Quem configura o encoder nos serviços do sistema (módulos novos em `modulos/13.60`, só locais):
  - RemoteplayDaemon (NPXS40102, o "dono" do modo 300) não importa a Venc: usa o libSceAvcap2, que é só cliente de IPC
    (`SceAvcap2Ipc`). O SceShellCore importa o Avcap2 e o libSceVcodec (a camada abaixo da Venc), não a Venc.
  - libSceAvcap2mvr (party/WebRTC, NPXS40109) importa a Venc, mas só em H.264 e VP9 (codec 1 ou 3), com presets
    1280x720, 1920x1080 e 3840x2160 a 29,97/59,94 e o campo de modo (+0x1c) em 0.
  - As tabelas de preset da Venc têm baixa latência em H.265 (8 e 10 bits) para 640, 960, 1280, 1920, 2560 e 3840 de
    largura: o 1080p em baixa latência existe na biblioteca. A recusa vem depois, na submissão, e o klog não mostra
    nada do kernel (nem a checagem de cota do VCN). O recurso 120 do árbitro tem orçamento vcn 20, igual ao da gravação
    em 2K (110).

## 20/12/2026 — 1080p em baixa latência resolvido; vira o padrão

- A causa veio da própria Venc. Cada erro dela chama `printf(formato, linha)` da libSceLibcInternal, que não chega ao
  klog (nem com `dup2(2, 1)` no jogo: o stdout dessa libc é outro). `sceKernelDlsym` na Venc e na LibcInternal devolve
  0x80020003; `sceKernelGetModuleInfo` dá os segmentos. Com eles, `WWHD_SEGUNDA_TELA_DEPURAR_VENC` troca a entrada do
  printf na tabela de importações da Venc (página 0xa4000, só leitura depois da carga: mprotect, troca, volta) por uma
  função nossa que manda o texto ao registro. Só age no mapa exato de segmentos do 13.60.
- A mensagem: `[VCODECLIBENC@d033002010:<bits por quadro>]` e `[SceVenc:A001:2145:-] error`. A camada de baixo
  recusa os bits por quadro (sub[2] +0x10): em 1080p, com pico de 10 Mbit/s, falham 333664 e 327680; com 9 Mbit/s
  (300297) passa. E os bits por quadro não podem ficar abaixo de pico / 30: 300000 com pico de 10 Mbit/s falha até em
  720p. Acima de 720p o alvo passa a 4,5 Mbit/s (pico 9). O modo 300 sempre aceitou 1080p; era a nossa taxa.
- Medido pelo Mac na tela de título, modo 300, 40 s cada:

  | | 1080p | 720p |
  |---|---|---|
  | QP mediano dos quadros P (p10/p90) | 25 (21/29) | 22 (18/25) |
  | taxa usada | 3,8 Mbit/s | 3,6 Mbit/s |
  | conversão RGBA→NV12 (SSE4.1) | 1,86 ms | 0,89 ms |
  | codificação | 2,88 ms | 1,53 ms |
  | memória do encoder | 23552 KiB | 21632 KiB |

  Ampliados para 2560x1440 (a tela do S25), os quadros de 1080p mostram letras, o selo HD e os contornos das nuvens
  visivelmente mais nítidos. Custa ~2,4 ms a mais no PS5, com a mesma taxa.
- Conversão: o laço escalar (4,63 ms em 1080p no PS5) ganhou um caminho SSE4.1 para o caso sem escala: 8 pixels por
  2 linhas, `_mm_madd_epi16` + `_mm_hadd_epi32` com a mesma conta inteira. Saída idêntica bit a bit ao escalar
  (RGBA e BGRA, larguras não múltiplas de 8); 1,86 ms no PS5.
- H.264 em 1080p (aparelho sem HEVC) roda no modo 100, como já era por projeto (baixa latência só com H.265).
- O Wi-Fi do Mac estava ruidoso nesse dia (ping ao PS5 de 13 ms de média e 89 ms de pico sem transmissão): os picos
  de envio dessas rodadas são dele, não do encoder.
- Teste final no S25 (20/12, manhã): aprovado pelo João ("tá bem bonito"). Com a imagem estável, 18,1 ms de média da
  imagem do jogo à tela (PS5 + rede 12,6, decodificação 6,2; 720p no modo 300 dava 12,8). Os engasgos do começo do
  teste vieram de varreduras de Wi-Fi de ~5 s no celular, pedidas pela localização do Google em nome do "Encontrar meu
  celular" da Samsung (`com.samsung.android.fmm`; `dumpsys wifiscanner`), em rajada (uma a cada 5–10 s) até 08:51:38. Durante
  cada varredura os quadros chegavam com 110–145 ms, e o controle atrasava junto; o PS5 não registrou nada.

## 20/12/2026 — revisão independente antes do commit

- A/B de QP: sem `_TAXA`, a fase de fábrica não voltava os QPs (a função saía cedo quando a taxa da Venc já bastava).
  Os A/B das notas rodaram com `_TAXA=10000000` e o registro mostra a volta a 35/51 em todos: a conclusão vale.
  Corrigido: os QPs mudam sozinhos, sem tocar na taxa.
- `st_vui.c`: o RPS predito agora segue a norma (7-61 e 7-62, com os deltas guardados e sem as entradas de dPoc 0), e
  a cor só é regravada se os três valores antigos forem da H.273. Conferido contra o CBS do ffmpeg em 520 SPS
  sintéticos (nenhum campo fora da cor mudou; todo SPS em que o ffmpeg lê HDR foi trocado) e nos 10 streams do x265.
- 10 bits em 1080p não funcionava: o passo do P010 era alinhado a 256 bytes (1920 pixels), e o SetDecodedFrame recusa
  com 0x80C70011 (linha 2098 da Venc). Alinhado a 256 pixels (4096 bytes) funciona: Main 10, cor BT.709.
- O gancho do printf só age na Venc com a impressão digital do módulo do 13.60 e restaura a proteção original da
  página, conferindo o retorno.
