/* Segunda tela universal do PS5.
 *
 * O jogo (port, emulador) entrega a imagem da segunda tela (o GamePad do Wii U, a tela de baixo do 3DS); a
 * biblioteca codifica em H.264 no encoder de hardware do PS5 e manda para um aparelho na rede local (o app
 * Android), que devolve o toque. Tudo dentro do processo do jogo e pelo caminho oficial do sistema: o recurso
 * MANUAL_ENCODE é pedido ao árbitro de recursos (libSceResourceArbitrator), que reserva a cota do VCN para o
 * jogo, e a codificação é a da libSceVenc. Nada de kernel.
 *
 * Custo com nenhum aparelho conectado: uma thread dormindo no accept. O encoder só é pedido ao sistema enquanto
 * um aparelho está conectado, e é devolvido quando ele sai (a gravação de fundo do sistema volta sozinha).
 *
 * Protocolo: PROTOCOLO.md. Threads: a da rede (aceita o aparelho, lê o toque) e a do encoder (converte e
 * codifica o quadro entregue). As funções abaixo podem ser chamadas de qualquer thread, menos st_ligar e
 * st_desligar de dentro dos callbacks (toque, mudou, registro, liberar): lá, st_desligar é ignorada. */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ST_DESLIGADA = 0,    /* st_ligar não foi chamada, ou st_desligar */
    ST_ESPERANDO,        /* servidor no ar, nenhum aparelho conectado */
    ST_CONECTANDO,       /* aparelho conectado; pedindo o encoder ao sistema */
    ST_TRANSMITINDO,     /* a imagem está indo para o aparelho */
    ST_SEM_REDE,         /* o console não tem endereço na rede, ou a porta não abriu */
    ST_SEM_ENCODER,      /* o sistema negou o encoder ou a codificação falhou (st_erro diz o código) */
    ST_ENCODER_RETOMADO, /* o sistema pediu o encoder de volta (Remote Play, transmissão, gravação) */
} st_estado_t;

typedef struct {
    uint16_t porta;           /* UDP do anúncio (o aparelho escuta nela); 0 = 9300. O TCP é efêmero: um título
                               * não pode abrir porta de número fixo (PROTOCOLO.md, Descoberta) */
    uint16_t largura, altura; /* do vídeo; 0 = 960x540. A Venc aceita 640x360, 960x540, 1280x720, 1920x1080 */
    uint16_t fps;             /* 30 ou 60; 0 = 60 */
    const char *jogo;         /* nome mostrado no aparelho (copiado) */
    uint16_t audio;           /* 1 = o jogo manda som (st_enviar_audio), PCM s16 estéreo 48 kHz; 0 = sem som */
    uint16_t codec;           /* o preferido: 1 = H.264 (0 também), 2 = H.265. O H.265 só vai para o aparelho que diz no
                               * OLA que o decodifica; os outros recebem H.264. Para trocar depois: st_preferir_codec */
    uint16_t modo_venc;       /* experimental: o modo de uso da Venc (preset+0x1c); 0 = 100, o padrão. 300/500/800 =
                               * baixa latência com intra-refresh e sem quadro-chave periódico, só para o aparelho
                               * que pede quadro-chave (PEDIR_CHAVE, bit 8 do OLA) e recebe H.265 */
    uint16_t bits_venc;       /* experimental: 10 = H.265 em 10 bits (Main10, preset+0x14); 0 ou 8 = 8 bits */
    uint32_t taxa_venc;       /* experimental: alvo da taxa de bits do H.265 em bit/s (pico 2x); 0 = o
                               * padrão: 5 Mbit/s até 720p, 4,5 Mbit/s acima */
    uint16_t qp_venc;         /* experimental: QP máximo do quadro-chave do H.265 (35 de fábrica no modo 300); 0 = o dela */
    uint16_t qp_p_venc;       /* experimental: QP máximo dos demais quadros do H.265 (51 de fábrica); 0 = o dela */
    uint16_t qp_alternar_s;   /* experimental (A/B): alterna os QPs acima e os de fábrica a cada tantos segundos */
    uint16_t depurar_venc;    /* depuração: as mensagens de erro da Venc no registro (só o firmware 13.60) */
    /* toque do aparelho, de 0 a 1 na imagem; chamado na thread da rede */
    void (*toque)(int apertado, float x, float y, void *ctx);
    /* opcional: o controle pareado no aparelho (o GamePad): botões com os bits do VPAD do Wii U e analógicos de
     * -32767 a 32767 (+y para cima); chamado na thread da rede a cada mudança, e com tudo zerado quando o aparelho
     * sai (nenhum botão fica apertado) */
    void (*controle)(uint32_t botoes, int16_t lx, int16_t ly, int16_t rx, int16_t ry, void *ctx);
    /* opcional: o movimento do aparelho (o giroscópio do GamePad), uma amostra por chamada, em ordem; thread da rede.
     * instante_ns: o relógio dos sensores do aparelho (só as diferenças contam); giro em rad/s e acel em m/s² (com a
     * gravidade), nos eixos do SDL: x para a direita, y para cima, z saindo da tela, com o aparelho deitado */
    void (*movimento)(uint64_t instante_ns, const float giro[3], const float acel[3], void *ctx);
    /* opcional: o estado mudou (thread da biblioteca) */
    void (*mudou)(st_estado_t estado, void *ctx);
    /* opcional: uma linha de registro, sem \n (o padrão é stderr) */
    void (*registro)(const char *linha, void *ctx);
    void *ctx;
} st_config_t;

/* Liga o servidor (idempotente: ligada, não faz nada). 0 = ok. */
int st_ligar(const st_config_t *cfg);
/* Desconecta o aparelho (TCHAU 1), devolve o encoder e para as threads. Espera elas terminarem (até ~2 s, o tempo
 * de o sistema confirmar a devolução). Chamar ao sair do jogo: a gravação de fundo do sistema volta com a devolução. */
void st_desligar(void);

/* Troca o codec preferido (1 = H.264, 2 = H.265): vale a partir da próxima conexão do aparelho. */
void st_preferir_codec(uint16_t codec);

st_estado_t st_estado(void);
/* O estado em poucas palavras, como um menu diz */
const char *st_descrever(st_estado_t estado);
/* IP e porta TCP (efêmera) do PS5, ex. "192.168.1.40:54895", ou "" sem rede. Devolve o tamanho escrito. */
int st_endereco(char *texto, int tamanho);
/* Nome do aparelho conectado, como ele se apresentou (UTF-8, até 32 bytes), ou "" sem aparelho. Devolve o tamanho. */
int st_aparelho(char *texto, int tamanho);
/* Último código de erro da Sony (ou errno) que levou a ST_SEM_ENCODER */
uint32_t st_erro(void);
/* Quadros enviados e bytes de vídeo desde que o aparelho conectou */
void st_contadores(uint64_t *quadros, uint64_t *bytes);

/* Há aparelho, o encoder está pronto e a vaga de quadro está livre: vale a pena preparar a imagem. */
int st_quer_quadro(void);
/* Entrega um quadro RGBA (bgra = 0) ou BGRA (bgra = 1) de largura x altura, linhas de "passo" bytes. Os
 * pixels são lidos na thread do encoder; quando a biblioteca não precisa mais deles, chama liberar(ctx_liberar)
 * (também quando recusa o quadro). Tamanho diferente do vídeo é escalado (vizinho mais próximo).
 * Com a vaga ocupada, o quadro novo toma o lugar do que esperava (o velho é liberado).
 * 0 = aceito; -1 = recusado (nenhum aparelho transmitindo), e liberar já foi chamado. */
int st_enviar_quadro(const void *pixels, int largura, int altura, int passo, int bgra,
                     void (*liberar)(void *), void *ctx_liberar);
/* O mesmo, com o instante em que o jogo produziu a imagem (st_agora_us() quando o quadro foi para a GPU): vai no
 * VIDEO e o aparelho mede o atraso de ponta a ponta. 0 = agora. */
int st_enviar_quadro_em(const void *pixels, int largura, int altura, int passo, int bgra, uint64_t capturado_us,
                        void (*liberar)(void *), void *ctx_liberar);
/* O relógio da biblioteca (CLOCK_MONOTONIC, µs) */
uint64_t st_agora_us(void);

/* O próximo quadro do vídeo sai quadro-chave (o aparelho também pede, quando perde a sequência). Qualquer thread. */
void st_pedir_chave(void);

/* O motor do GamePad: "bits" bits de 1/120 s (até 120), o bit i em padrao[i / 8] >> (i % 8) & 1; troca o padrão que
 * estiver tocando no aparelho, e 0 bits (ou padrao NULL) o para. Não espera a rede (vale o último pedido); sem
 * aparelho, descarta. Qualquer thread. */
void st_vibrar(const uint8_t *padrao, int bits);

/* Há aparelho tocando o som (só com audio = 1): vale a pena preparar o som. Leitura sem trava. */
int st_quer_audio(void);
/* Som do alto-falante do GamePad: "amostras" amostras estéreo intercaladas (E, D), s16, 48 kHz. Copia e volta
 * na hora (a thread de som do jogo não espera a rede); sem aparelho, descarta. */
void st_enviar_audio(const int16_t *pcm, int amostras);

#ifdef __cplusplus
}
#endif
