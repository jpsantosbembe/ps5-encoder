# Protocolo da segunda tela (versão 1)

Inteiros little-endian em tudo.

## Descoberta (UDP 9300)

Um título do PS5 não pode abrir porta de número fixo (o bind dá EACCES, medido em 19/12/2026), só porta efêmera, que o
sistema escolhe. Então o PS5 abre a conexão TCP numa porta efêmera e **se anuncia por broadcast UDP para a porta 9300**
(255.255.255.255 e o broadcast da sub-rede), uma vez por segundo enquanto a segunda tela está ligada. O aparelho escuta
UDP 9300, mostra o que achou (jogo e IP) e conecta por TCP no IP de origem do pacote, na porta anunciada. No Android,
segurar um `WifiManager.MulticastLock` enquanto procura (sem ele muitos aparelhos descartam broadcast).

**ANUNCIO** (PS5 → rede, UDP, 80 bytes, sem o cabeçalho de 8 bytes do TCP):

| deslocamento | tipo | campo |
|---|---|---|
| 0 | char[4] | `STLA` |
| 4 | u16 | versão (1) |
| 6 | u16 | porta TCP |
| 8 | u16 | largura do vídeo |
| 10 | u16 | altura do vídeo |
| 12 | u16 | flags: bit 0 = ocupado (já há um aparelho conectado) |
| 14 | u16 | reservado (0) |
| 16 | char[64] | nome do jogo (UTF-8, terminado em zero) |

O IP do PS5 é o de origem do pacote. Pacote com outro `STLA`/versão é ignorado. Como fallback, o aparelho pode aceitar
IP e porta digitados.

## Conexão (TCP)

Um aparelho por vez: o segundo que conecta recebe TCHAU (motivo 4). Toda mensagem é um cabeçalho de 8 bytes seguido do
conteúdo:

| deslocamento | tipo | campo |
|---|---|---|
| 0 | u8 | tipo |
| 1 | u8 | flags |
| 2 | u16 | reservado (0) |
| 4 | u32 | tamanho do conteúdo |

## Mensagens

**1 OLA** (aparelho → PS5), a primeira, em até 3 s depois de conectar:
`u16 versão (1)`, `u16 largura da tela`, `u16 altura da tela`, `u16 codecs`, `u32 código de pareamento (0 por enquanto)`,
`char nome[32]` (UTF-8, terminado em zero). 44 bytes.
`codecs`: os que o aparelho decodifica, um bit cada: bit 0 = H.264, bit 1 = H.265. 0 = só H.264 (era o campo reservado;
os apps antigos mandam 0). O PS5 só manda H.265 a quem marcou o bit 1. Bit 8: o aparelho manda PEDIR_CHAVE quando perde a
sequência; só com ele (e em H.265) o PS5 usa o modo de baixa latência da Venc, que não tem quadro-chave periódico. Sem ele,
o modo 100, com quadro-chave periódico.

**2 BEMVINDO** (PS5 → aparelho), depois que o sistema concedeu o encoder:
`u16 versão (1)`, `u16 codec (1 = H.264, 2 = H.265)`, `u16 largura`, `u16 altura`, `u16 fps`, `u16 áudio`, `char jogo[64]`. 76 bytes.
`áudio`: 0 = o jogo não manda som; 1 = manda AUDIO em PCM s16le estéreo a 48 kHz (o alto-falante do GamePad).

**3 VIDEO** (PS5 → aparelho): um quadro codificado. Flags bit 0 = quadro-chave (IDR, com os parâmetros na frente: SPS e PPS; no H.265, VPS, SPS e PPS).
`u32 número do quadro`, `u32 reservado`, `u64 instante em µs (relógio do PS5)`, depois o quadro em Annex B
(com os códigos de início `00 00 00 01`). O primeiro VIDEO é sempre chave. O instante é o de quando o jogo produziu a
imagem (o quadro dele foi para a GPU), no CLOCK_MONOTONIC do PS5: com o relógio acertado (ver PING), o aparelho mede o
atraso de ponta a ponta. Não é horário de exibição: o aparelho mostra cada quadro assim que decodifica.

**4 TOQUE** (aparelho → PS5): flags bit 0 = apertado (0 = soltou). `u16 x`, `u16 y`, de 0 a 65535 na imagem.
Mandar quando muda; com o dedo parado e apertado, repetir o último TOQUE a cada 100 ms (o PS5 solta sozinho depois de
1 s sem nenhum TOQUE, para um aparelho que caiu não deixar o dedo apertado; PING e as outras mensagens não contam).

**5 ESTADO** (PS5 → aparelho, reservado: o PS5 ainda não manda): `u8 estado`, `u8 reservado[3]`, `u32 erro`. Estados (`st_estado_t`): 0 desligada, 1 esperando o aparelho, 2 conectando, 3 transmitindo, 4 sem rede, 5 o sistema negou o encoder, 6 o sistema pegou o encoder de volta.

**6 PING** (qualquer lado) com `u64` livre; **7 PONG** devolve o mesmo conteúdo, o quanto antes. O PS5 manda PING a cada
segundo e o aparelho **tem** que responder: sem nenhuma mensagem do aparelho por 5 s, o PS5 o dá por sumido e fecha a
conexão (o Wi-Fi caiu sem FIN). O aparelho pode medir o atraso com o próprio PING.

O PING do PS5 leva o instante dele em µs (o mesmo relógio do VIDEO). Para acertar o relógio: a cada PING do PS5,
`d = chegada_local − valor`; a cada PONG do próprio PING, `rtt = agora − valor`. Com `d_min` e `rtt_min` de uma janela
(uns 10 s), `deslocamento ≈ d_min − rtt_min / 2`, e o instante de um VIDEO no relógio local é `instante + deslocamento`.

**9 AUDIO** (PS5 → aparelho, só com `áudio` = 1 no BEMVINDO): o som do alto-falante do GamePad.
`u32 número do bloco`, `u32 amostras` (por canal), `u64 instante em µs (relógio do PS5)`, depois as amostras PCM s16le
intercaladas (E, D, E, D...). Blocos de uns 10 ms (480 amostras, 1920 bytes); sem som, o PS5 continua mandando (silêncio),
para o aparelho manter o ritmo. ~1,5 Mbit/s. Tocar com o menor buffer que não falhe; atraso é pior que um estalo.

**10 CONTROLE** (aparelho → PS5): o controle pareado no aparelho, que é o GamePad (o DualSense é só o Pro Controller).
`u32 número`, `u32 botões` (os bits do VPAD do Wii U: A 0x8000, B 0x4000, X 0x2000, Y 0x1000, ←0x800, →0x400, ↑0x200,
↓0x100, ZL 0x80, ZR 0x40, L 0x20, R 0x10, + 0x8, − 0x4, HOME 0x2, clique direito 0x20000, clique esquerdo 0x40000),
`i16 lx, ly, rx, ry` (−32767 a 32767, y positivo para cima), `u64 instante do aperto` e `u64 instante da escrita`, em µs
no relógio do PS5 (0 = relógio ainda não acertado; servem só para medir o atraso). 32 bytes. Mandar a cada mudança; o PS5
solta tudo quando o aparelho sai.

**11 MOVIMENTO** (aparelho → PS5): o giroscópio do GamePad. `u16 n` (1 a 16), `u16 reservado`, `u32 reservado`, depois
`n` amostras de 32 bytes, em ordem: `u64 instante em ns` (o relógio dos sensores do aparelho: só as diferenças contam),
`f32 giro[3]` em rad/s e `f32 acel[3]` em m/s² (com a gravidade). Eixos de quem segura o aparelho deitado com a tela para
si (os do SDL): x para a direita, y para cima, z saindo da tela; parado e em pé, acel y ≈ +9,8. Uns 200 Hz, sem juntar
amostras (o PS5 integra todas). O PS5 só usa o movimento com o jogo no modo GamePad.

**12 VIBRAR** (PS5 → aparelho): o motor do GamePad. `u8 bits` (0 a 120), `u8 reservado[3]`, `u8 padrão[16]` (20 bytes;
os 120 bits cabem nos 15 primeiros, o último é zero): o bit i
(`padrão[i / 8] >> (i % 8) & 1`) liga o motor por 1/120 s. Um padrão novo troca o que estiver tocando; no fim, para;
0 bits para já. O jogo manda o próximo quando o atual acaba.

**13 PEDIR_CHAVE** (aparelho → PS5), sem conteúdo: o aparelho perdeu a sequência do vídeo (decodificador reiniciado,
quadros descartados por atraso) e o próximo VIDEO deve ser quadro-chave. Necessário: a Venc roda em baixa latência,
sem quadro-chave periódico. O aparelho repete o pedido enquanto a chave não chega, no máximo um a cada 200 ms (um pedido
perdido, ou um quadro que não saiu chave, não pode deixar a imagem parada); o PS5 junta os pedidos que chegam entre dois
quadros. Quem manda PEDIR_CHAVE marca o bit 8 do campo codecs do OLA.

**8 TCHAU** (qualquer lado): `u8 motivo`, `u8 reservado[3]`, `u32 erro`. Motivos: 1 o jogo desligou a segunda tela,
2 o sistema negou o encoder, 3 o sistema pegou o encoder de volta (Remote Play, transmissão), 4 outro aparelho já está
conectado, 5 versão não suportada, 6 o aparelho saiu.

O PS5 não fica preso numa rede lenta: uma mensagem que não sai inteira em 1,5 s fecha a conexão (sem TCHAU, para o
framing não se misturar). Do outro lado, uma mensagem do aparelho (OLA, TOQUE, PING...) que não chega inteira em 3 s
também fecha a conexão. O TCHAU sai depois do último VIDEO e do último AUDIO. Depois de um TCHAU 2 ou 3, o PS5 recusa (TCHAU 2) quem
conectar nos próximos 10 a 60 s: cada pedido do encoder para a gravação de fundo do sistema; depois de cinco pedidos
negados seguidos, deixa de pedir até a segunda tela ser religada no jogo.

Mensagem de tipo desconhecido é ignorada (pular `tamanho` bytes): versões novas acrescentam tipos sem quebrar as velhas.
