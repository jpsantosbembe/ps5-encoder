# Segunda tela do PS5 — feita 100% com IA

A tela do GamePad do Wii U no celular, com um jogo rodando no PS5.

O jogo entrega a imagem da segunda tela. O **encoder de vídeo de hardware do PS5** (`libSceVenc`) a codifica em H.265
ou H.264, e ela vai pela rede local para um **app Android nativo**. O app mostra a imagem e toca o som. Na volta ele
manda ao PS5 o toque, os botões e analógicos do controle pareado no celular e o giroscópio; e recebe a vibração.
Celular e controle juntos fazem o papel do GamePad, e o DualSense fica como Pro Controller.

Tudo roda **dentro do processo do jogo** e **pelo caminho oficial do sistema**: o recurso `MANUAL_ENCODE` é pedido ao
árbitro de recursos (`libSceResourceArbitrator`), que reserva a cota do VCN para o jogo, a mesma usada pela gravação de
fundo. Não há payload externo nem escrita no kernel. Até onde sabemos, é a primeira vez que o encoder de hardware do
PS5 é usado por homebrew para codificar quadros arbitrários.

O primeiro alvo é o port de *The Legend of Zelda: The Wind Waker HD* para PS5
([griches/PS5_WindWakerHD](https://github.com/griches/PS5_WindWakerHD)). A biblioteca é genérica e serve para qualquer
port ou emulador que tenha uma segunda tela, como o GamePad do Wii U ou a tela de baixo do 3DS.

## O que funciona

Testado num PS5 no firmware 13.60 com um Galaxy S25 Ultra.

- **Vídeo:** 1280x720 a 30 quadros por segundo, em H.265. O app oferece H.264 a quem não decodifica H.265.
- **Tempos no PS5:** cerca de 2 ms por quadro para converter e codificar.
- **Atraso da imagem:** cerca de 15 ms de média até o celular, no modo de baixa latência da Venc.
- **Som:** o alto-falante do GamePad, em PCM.
- **Toque:** um dedo, na tela inteira do celular.
- **Controle:** um controle Bluetooth pareado no celular vira os botões e analógicos do GamePad. Do aperto até a
  chegada no PS5 são cerca de 4 ms.
- **Giroscópio e acelerômetro:** os do celular, a 200 Hz, para a mira por movimento.
- **Vibração:** no motor do controle, quando o Android o enxerga; senão, no celular.
- **Quadro-chave sob pedido:** sem quadro-chave periódico; o app pede um quando perde a sequência.
- **Avisos pelo próprio PS5:** notificação do sistema ao conectar e ao cair. Enquanto o jogo espera o GamePad, aparece
  a caixa de mensagem do sistema. Quando o celular cai, o jogo pausa e pede o GamePad de volta, como no Wii U.

## Estrutura

| pasta | o que tem |
|---|---|
| `segunda-tela/include`, `segunda-tela/src` | a biblioteca em C para o PS5: rede, encoder, áudio e entrada |
| `segunda-tela/stubs` | stubs de link das bibliotecas do sistema (só as assinaturas) |
| `segunda-tela/android` | o app Android (Kotlin, Jetpack Compose, MediaCodec) e o módulo `protocolo`, com testes |
| `segunda-tela/port-wwhd` | a integração com o port do Wind Waker HD: a cola (`segunda_tela_ps5.cpp`) e o script que aplica os trechos na árvore do port (`aplicar.py`) |
| `segunda-tela/PROTOCOLO.md` | o protocolo entre o PS5 e o aparelho |
| `segunda-tela/ferramentas` | um PS5 falso em Python, para testar o app sem console, e um cliente de teste para o computador (mostra o vídeo no ffplay) |
| `teste`, `injetor` | os primeiros testes da Venc (um payload e um injetor que o roda dentro do jogo) |
| `ferramentas` | scripts de engenharia reversa: nomes por NID, imports, desmontagem |
| `notas` | as anotações da pesquisa: structs, erros, a cota do VCN, o caminho oficial, medições |

## A biblioteca

A API está em [`segunda-tela/include/segunda_tela.h`](segunda-tela/include/segunda_tela.h):

1. O jogo chama `st_ligar` com a resolução e os callbacks: toque, controle, movimento e mudança de estado.
2. A cada quadro, pergunta `st_quer_quadro()`. Se a resposta for sim, entrega os pixels BGRA com `st_enviar_quadro`.
3. O som entra com `st_enviar_audio` e a vibração com `st_vibrar`.

Quando não há aparelho conectado, o custo é uma thread dormindo. O encoder só é pedido ao sistema enquanto há um
aparelho conectado e é devolvido quando ele sai; aí a gravação de fundo do sistema volta sozinha.

Para compilar, use o [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk). No caso do Wind Waker HD, a biblioteca
entra no eboot do port:

```sh
python3 segunda-tela/port-wwhd/aplicar.py <árvore do PS5_WindWakerHD> segunda-tela
cp segunda-tela/port-wwhd/segunda_tela_ps5.cpp <árvore do PS5_WindWakerHD>/ps5/src/
```

Depois disso, compile o port como de costume. O `build-st.sh` é o roteiro da máquina de build do autor; use-o como
exemplo e ajuste os caminhos.

## O app Android

Android 12 ou mais novo (minSdk 31). Ele acha o PS5 sozinho na rede pelo anúncio UDP na porta 9300.

```sh
cd segunda-tela/android
./gradlew :protocolo:test :app:assembleDebug
```

O `macos27` é um lançador do Gradle para o macOS 27, cujo JDK quebra com o `./gradlew` normal. Em outros sistemas, use
o `./gradlew`.

## O que não está aqui

- **Nenhum binário da Sony** nem nada derivado deles: módulos decifrados, saída de descompilador ou desmontagem. As
  notas descrevem só comportamento e estruturas, observados no console. As ferramentas de `ferramentas/` trabalham
  sobre os módulos do seu próprio console.
- **Código GPL de terceiros:** o injetor usa o `elfldr.c` e o `pt.c` do
  [ps5-payload-dev/elfldr](https://github.com/ps5-payload-dev/elfldr) e cabeçalhos do OnionHEN. Copie-os para
  `injetor/` antes de compilar.
- **Nenhum arquivo do jogo.** Use o seu próprio dump.

## Requisitos

- Um PS5 com homebrew e um carregador de payloads. Testado no firmware 13.60.
- O port do jogo, compilado por você a partir do seu dump.
- Um celular Android 12 ou mais novo na mesma rede. Um controle Bluetooth acoplado é opcional (como o GameSir G8+, que
  deixa o conjunto com cara de GamePad).

## Licença

Domínio público ([Unlicense](LICENSE)): copie, mude, use e distribua como quiser, sem pedir e sem citar. Só não vale
para o que é de terceiros: os trechos do port que o `aplicar.py` cita para achar onde aplicar seguem a licença do port
(GPL-3.0 e MPL-2.0), e o injetor, compilado junto com o elfldr (GPL-3.0), vira uma obra GPL-3.0.
