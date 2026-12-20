/* Segunda tela: o encoder de hardware pelo caminho oficial do sistema.
 *
 * 1. Recurso MANUAL_ENCODE (120) pedido ao árbitro de recursos do sistema (libSceResourceArbitrator, IPC com o
 *    SceShellUI), como a libSceVideoRecording faz. Concedido, o sistema reserva no kernel uma vaga da cota do VCN
 *    em nome deste processo (appid, pid, id 120). Para isso pode parar a gravação de fundo do sistema, que volta
 *    sozinha quando o recurso é devolvido.
 * 2. libSceVenc com o id da vaga no preset (+0x24): o kernel acha a vaga a cada envio ao VCN.
 * 3. No fim: encoder apagado, recurso devolvido (STOP) e callback retirado.
 * Se o sistema pedir o recurso de volta (callback do tipo 2 com STOP), avisa quem abriu, que deve fechar logo
 * (o árbitro dá uns 5 s antes de tirar à força).
 *
 * Estruturas da Venc: engenharia reversa da libSceVenc do 13.60 (ps5-encoder/notas/achados.md). */
#include "st_interno.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ---- libkernel ---- */
int sceKernelAllocateDirectMemory(off_t inicio, off_t fim, size_t tamanho, size_t alinhamento, int tipo, off_t *fisico);
int sceKernelMapDirectMemory(void **endereco, size_t tamanho, int protecao, int flags, off_t fisico, size_t alinhamento);
int sceKernelReleaseDirectMemory(off_t fisico, size_t tamanho);
int sceKernelMunmap(void *endereco, size_t tamanho);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelUsleep(unsigned int microssegundos);

int sceKernelLoadStartModule(const char *caminho, size_t argc, const void *argv, uint32_t flags, void *opcoes, int *resultado);
const char *sceKernelGetFsSandboxRandomWord(void);

#define TIPO_MEMORIA 12   /* memória direta do tipo que o driver de vídeo usa para a GPU */
#define PROT_CPU_GPU 0x33 /* CPU e GPU, leitura e escrita */
#define ALINHAMENTO 0x10000

/* ---- libSceResourceArbitrator (nomes achados pelo NID) ---- */
typedef void (*st_arb_cb)(uint32_t recurso, uint32_t tipo, void *dados);
int sceResourceArbitratorSetCallback(uint32_t recurso, st_arb_cb cb, void *dados_usuario);
int sceResourceArbitratorClearCallback(uint32_t recurso);
int sceResourceArbitratorChangeState(uint32_t recurso, const char *estado, uint64_t dica, uint32_t pid);

#define RECURSO_MANUAL_ENCODE 120u
#define ARB_RESULTADO 1u /* resposta a um ChangeState nosso */
#define ARB_PEDIDO 2u    /* o sistema pede uma mudança (STOP: quer o encoder de volta) */

/* erros nossos (o resto é código da Sony ou errno) */
#define ST_ERRO_NEGADO 0x53540001u     /* o árbitro negou o recurso */
#define ST_ERRO_SEM_RESPOSTA 0x53540002u
#define ST_ERRO_MEMORIA 0x53540003u
#define ST_ERRO_SAIDA 0x53540004u      /* o encoder não devolveu o quadro a tempo */

/* ---- módulos ----
 * O carregador do título não carrega sozinho a libSceVenc e a libSceResourceArbitrator (não estão entre os
 * módulos que um título recebe na partida): chamar uma importação delas antes de carregar derruba o processo
 * (exit 0x8b). Carregadas aqui, pelo caminho do sandbox do título, as importações se resolvem na 1a chamada. */
static int carregar(const char *nome) {
    char caminho[160];
    int r = -1, res = 0;
    const char *palavra = sceKernelGetFsSandboxRandomWord();
    if (palavra && *palavra) {
        snprintf(caminho, sizeof caminho, "/%s/common/lib/%s", palavra, nome);
        r = sceKernelLoadStartModule(caminho, 0, NULL, 0, NULL, &res);
    }
    if (r < 0) {
        snprintf(caminho, sizeof caminho, "/system/common/lib/%s", nome);
        r = sceKernelLoadStartModule(caminho, 0, NULL, 0, NULL, &res);
    }
    st_log("%s: módulo 0x%08x", nome, (uint32_t)r);
    return r;
}

static int g_modulos; /* 1 carregados, -1 falhou (código em g_modulos_erro) */
static uint32_t g_modulos_erro;

static uint32_t carregar_modulos(void) {
    if (g_modulos > 0) return 0;
    if (g_modulos < 0) return g_modulos_erro;
    int r = carregar("libSceResourceArbitrator.sprx");
    if (r >= 0) r = carregar("libSceVenc.sprx");
    g_modulos = r >= 0 ? 1 : -1;
    g_modulos_erro = r >= 0 ? 0 : (uint32_t)r;
    return g_modulos_erro;
}

/* ---- libSceVenc ---- */
typedef struct {
    uint64_t size;                        /* 0x38 */
    uint32_t codec, width, height, depth; /* codec 1 = H.264, 2 = H.265, 3 = VP9 */
    uint32_t taxa;                        /* quadros por segundo x100: 2997 ou 5994 */
    uint32_t escala;                      /* modo de uso: 100 = o padrão (300/500/800: baixa latência com intra-refresh) */
    uint32_t modo;                        /* 3, como a captura do sistema */
    uint32_t cota;                        /* +0x24: id da vaga de cota do VCN = recurso concedido pelo árbitro */
    uint64_t f28;                         /* 1 */
    uint32_t f30, pad;
} venc_preset;
typedef struct { uint64_t size; void *sub[12]; } venc_config; /* 0x68 */
typedef struct { uint64_t size; uint8_t b[0x30]; } venc_sub38;
typedef struct { uint64_t size; uint8_t b[0x08]; } venc_sub10;
typedef struct { uint64_t size; uint8_t b[0x18]; } venc_sub20; /* config 3: passo e formato */
typedef struct { uint64_t size; uint8_t b[0x20]; } venc_sub28;
typedef struct { uint64_t size; void *p1, *p2, *p3; } venc_start;
typedef struct { uint64_t size, length; void *address; } venc_block;
typedef struct { uint64_t size, length; void *address; uint8_t flag, pad[7]; } venc_region;
typedef struct { uint64_t size; venc_block *a; venc_region *b, *c; } venc_memory;
typedef struct { uint64_t size; venc_region *region; uint32_t width, pitch, height, zero; } venc_frame;
typedef struct { uint64_t size, length; void *address; } venc_stream;
typedef struct { uint64_t size; uint8_t b[0x28]; } venc_pic; /* tipo do quadro em +0xc: 1 = I, 3 = P */
typedef struct { uint64_t size; uint8_t b[0x08]; } venc_pic2;
typedef struct {
    uint64_t size; /* 0x50 */
    uint8_t valido, pad[7];
    void *p10;
    venc_pic *pic;
    void *p20, *p28;
    venc_pic2 *pic2;
    void *p38, *p40, *p48;
} venc_info;
typedef struct { uint64_t size, status; venc_stream *stream; venc_info *info; void *extra; } venc_output;
typedef struct { uint64_t size; uint8_t sps[0x80]; uint64_t sps_len; uint8_t pps[0x80]; uint64_t pps_len; } venc_header;
/* o do H.265 (QueryHeader exige o tamanho exato de cada codec; outro tamanho dá 0x80C7000F) */
typedef struct {
    uint64_t size; /* 0x1a0 */
    uint8_t vps[0x80];
    uint64_t vps_len;
    uint8_t sps[0x80];
    uint64_t sps_len;
    uint8_t pps[0x80];
    uint64_t pps_len;
} venc_header_hevc;
/* Get/SetConfig: até 11 blocos; o 3º (sub[2]) é a taxa de bits. Leitura da Venc 13.60 (SetConfig em 0x69f0: encoder,
 * parâmetros; aplica em 0xdf90). No modo 100 a Venc refaz pico = 2 x alvo e media = alvo: basta o alvo. */
typedef struct { uint64_t size; void *sub[11]; } venc_params; /* 0x60 */
typedef struct { uint64_t size; uint32_t alvo, pico, media, qp_a, qp_b, f1c; } venc_taxa; /* 0x20 */
/* sub[1] (sceVencSetPictureConfig): o tipo do PRÓXIMO quadro. tipo 1 = intra (vira 2 em enc+0x3b4, zerado depois do
 * SetDecodedFrame: vale um quadro só), 7 = outro (vira 3, sem significado provado); modo 0 = mantém o atual. A Venc
 * mesma põe 2 ali quando descarta um quadro estourado, para recuperar as referências. Leitura da 13.60, 19/12/2026. */
typedef struct { uint64_t size; uint32_t tipo, modo; } venc_quadro_cfg; /* 0x10 */

_Static_assert(sizeof(venc_preset) == 0x38, "preset");
_Static_assert(sizeof(venc_config) == 0x68, "config");
_Static_assert(sizeof(venc_region) == 0x20, "region");
_Static_assert(sizeof(venc_frame) == 0x20, "frame");
_Static_assert(sizeof(venc_output) == 0x28, "output");
_Static_assert(sizeof(venc_info) == 0x50, "info");
_Static_assert(sizeof(venc_header) == 0x118, "header");
_Static_assert(sizeof(venc_header_hevc) == 0x1a0, "header hevc");
_Static_assert(sizeof(venc_params) == 0x60, "params");
_Static_assert(sizeof(venc_taxa) == 0x20, "taxa");

int sceVencQueryPreset(venc_preset *preset, venc_config *config, venc_start *inicio);
int sceVencQueryHeader(venc_config *config, void *cabecalho);
int sceVencQueryMemorySize(venc_config *config, venc_memory *memoria);
int sceVencCreateEncoder(venc_config *config, venc_memory *memoria, void **encoder);
int sceVencDeleteEncoder(void *encoder);
int sceVencStartEncode(void *encoder, venc_start *inicio);
int sceVencStopEncode(void *encoder);
int sceVencMapMemory(void *encoder, venc_region *regiao);
int sceVencUnmapMemory(void *encoder, venc_region *regiao);
int sceVencSetDecodedFrame(void *encoder, venc_frame *quadro);
int sceVencGetCoded(void *encoder, venc_output *saida);
int sceVencGetConfig(void *encoder, venc_params *p);
int sceVencSetConfig(void *encoder, venc_params *p);

#define VENC_AINDA_NAO 0x80c70101u /* GetCoded: o quadro ainda não saiu */
#define VENC_SAIDA_PARCIAL 0x80c70200u

/* ---- memória direta ---- */
typedef struct {
    void *addr;
    size_t len;
    off_t phys;
} bloco;

static int alocar(bloco *m, size_t len) {
    m->len = (len + ALINHAMENTO - 1) & ~(size_t)(ALINHAMENTO - 1);
    m->addr = NULL;
    m->phys = -1;
    int r = sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), m->len, ALINHAMENTO, TIPO_MEMORIA, &m->phys);
    if (r) {
        st_log("memória direta de %zu bytes: 0x%08x", m->len, (uint32_t)r);
        m->phys = -1;
        return r;
    }
    r = sceKernelMapDirectMemory(&m->addr, m->len, PROT_CPU_GPU, 0, m->phys, ALINHAMENTO);
    if (r) {
        st_log("mapear %zu bytes: 0x%08x", m->len, (uint32_t)r);
        sceKernelReleaseDirectMemory(m->phys, m->len);
        m->phys = -1;
        m->addr = NULL;
        return r;
    }
    memset(m->addr, 0, m->len);
    return 0;
}

static void liberar(bloco *m) {
    if (m->addr) sceKernelMunmap(m->addr, m->len);
    if (m->phys >= 0) sceKernelReleaseDirectMemory(m->phys, m->len);
    m->addr = NULL;
    m->phys = -1;
}

/* ---- árbitro ---- */
/* A resposta chega na thread do cliente do árbitro (SceResourceArbitratorWorker). */
/* Respostas contadas por tipo: uma resposta atrasada de um pedido anterior (RUNNING depois do prazo) não pode
 * ser tomada pela do pedido seguinte (STOP), e vice-versa. */
static volatile int g_arb_resp_running; /* ARB_RESULTADO com RUNNING entre os estados */
static volatile int g_arb_resp_outras;  /* ARB_RESULTADO sem RUNNING (a resposta do STOP) */
static volatile int g_arb_concedido;    /* a última resposta com RUNNING veio "ok" */
static void (*volatile g_retomado)(void *);
static void *volatile g_retomado_ctx;

/* dados do evento: +0 resultado (1 = ok), +4 quantos estados (até 5), +8 dados do usuário, estados de 0x20 bytes
 * a partir de +0x18 */
static int dados_tem_estado(const uint8_t *d, const char *estado) {
    uint32_t n;
    memcpy(&n, d + 4, sizeof n);
    if (n > 5) n = 5;
    for (uint32_t i = 0; i < n; i++)
        if (strncmp((const char *)d + 0x18 + i * 0x20, estado, 0x20) == 0) return 1;
    return 0;
}

/* os estados do evento, para o registro ("RUNNING,STOP"), com cada um limitado aos 0x20 bytes do campo */
static void dados_estados(const uint8_t *d, char *texto, size_t tam) {
    uint32_t n;
    memcpy(&n, d + 4, sizeof n);
    if (n > 5) n = 5;
    size_t k = 0;
    texto[0] = 0;
    for (uint32_t i = 0; i < n && k + 1 < tam; i++)
        k += (size_t)snprintf(texto + k, tam - k, "%s%.32s", i ? "," : "", (const char *)d + 0x18 + i * 0x20);
}

static void arb_callback(uint32_t recurso, uint32_t tipo, void *dados) {
    if (recurso != RECURSO_MANUAL_ENCODE || !dados) return;
    const uint8_t *d = dados;
    if (tipo == ARB_RESULTADO) {
        if (dados_tem_estado(d, "RUNNING")) {
            g_arb_concedido = d[0] == 1;
            __atomic_add_fetch(&g_arb_resp_running, 1, __ATOMIC_SEQ_CST);
        } else {
            __atomic_add_fetch(&g_arb_resp_outras, 1, __ATOMIC_SEQ_CST);
        }
    } else if (tipo == ARB_PEDIDO) {
        char estados[200];
        dados_estados(d, estados, sizeof estados);
        const int parar = dados_tem_estado(d, "STOP");
        st_log("árbitro: o sistema pede o encoder (estados %s)", estados[0] ? estados : "nenhum");
        void (*f)(void *) = g_retomado;
        if (parar && f) f(g_retomado_ctx);
    }
}

static int arb_esperar(volatile int *contador, int antes, int ms) {
    for (int i = 0; i < ms / 5; i++) {
        if (__atomic_load_n(contador, __ATOMIC_SEQ_CST) != antes) return 1;
        sceKernelUsleep(5000);
    }
    return __atomic_load_n(contador, __ATOMIC_SEQ_CST) != antes;
}

/* ---- encoder ---- */
static int g_retidos; /* encoders cuja memória ficou retida (ver st_enc_fechar) */
static uint32_t g_modo_uso = 100; /* preset+0x1c; só lido em st_enc_abrir */

void st_enc_modo(uint32_t modo) {
    __atomic_store_n(&g_modo_uso, modo ? modo : 100u, __ATOMIC_RELAXED);
}

struct st_encoder {
    void *enc;
    int largura, altura, arbitro;
    int hevc; /* 1 = H.265 */
    uint32_t passo;
    int iniciado, mapeado;
    int suspeito; /* o VCN não devolveu um quadro a tempo: pode ainda estar usando a memória */
    int pedir_chave;     /* o próximo quadro sai intra (st_enc_pedir_chave) */
    int pedidos_logados; /* os primeiros pedidos vão ao registro com o resultado */
    venc_preset preset;
    venc_sub38 c1;
    venc_sub10 c2;
    venc_sub20 c3;
    venc_config cfg;
    venc_sub28 s1;
    venc_sub10 s2, s3;
    venc_start st;
    venc_block ma;
    venc_region mb, mc, reg;
    venc_memory mem;
    bloco a, b, c, quadro, saida;
    uint8_t cab[0x190]; /* VPS (só H.265), SPS e PPS, até 0x80 cada e o código de início */
    uint32_t cab_tam;
};

static uint32_t agora_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

/* VPS, SPS ou PPS do cabeçalho, com o código de início se ele não veio */
static void cab_juntar(st_encoder *e, const uint8_t *p, uint64_t n) {
    static const uint8_t inicio[4] = {0, 0, 0, 1};
    if (n < 4 || n > 0x80) return;
    if (memcmp(p, inicio, 4) != 0 && memcmp(p, inicio + 1, 3) != 0) {
        memcpy(e->cab + e->cab_tam, inicio, 4);
        e->cab_tam += 4;
    }
    memcpy(e->cab + e->cab_tam, p, n);
    e->cab_tam += (uint32_t)n;
}

/* Unidades NAL do quadro (Annex B). Tipo: no H.264, os 5 bits de baixo; no H.265, os 6 bits depois do primeiro. */
static int tipo_nal(uint8_t b, int hevc) { return hevc ? (b >> 1) & 0x3f : b & 0x1f; }

/* o tipo do primeiro NAL de imagem (H.264 1..5; H.265 0..31), -1 sem nenhum */
static int primeira_imagem(const uint8_t *p, uint32_t n, int hevc) {
    for (uint32_t i = 0; i + 3 < n; i++) {
        if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) continue;
        const int t = tipo_nal(p[i + 3], hevc);
        if (hevc ? t <= 31 : t >= 1 && t <= 5) return t;
    }
    return -1;
}

/* o quadro traz os parâmetros (SPS no H.264, VPS no H.265) em qualquer posição (pode vir um AUD antes) */
static int tem_parametros(const uint8_t *p, uint32_t n, int hevc) {
    const int quer = hevc ? 32 : 7;
    for (uint32_t i = 0; i + 3 < n; i++)
        if (p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1 && tipo_nal(p[i + 3], hevc) == quer) return 1;
    return 0;
}

/* quadro-chave: IDR no H.264 (5); IDR_W_RADL, IDR_N_LP ou CRA no H.265 (19, 20, 21) */
static int tem_idr(const uint8_t *p, uint32_t n, int hevc) {
    for (uint32_t i = 0; i + 3 < n; i++) {
        if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) continue;
        const int t = tipo_nal(p[i + 3], hevc);
        if (hevc ? t >= 19 && t <= 21 : t == 5) return 1;
    }
    return 0;
}

/* A taxa de bits. O padrão da Venc no modo 100 é um quarto do teto do nível, e no mesmo tamanho o nível do H.265 é
 * mais baixo (720p: ~2,5 a 3 Mbit/s contra 5 do H.264). Para o H.265 não sair com menos dados que o H.264, o alvo
 * dele sobe para o do H.264. Registra o que a Venc tem e o que ficou. */
#define ALVO_H264_BPS 5000000u /* o padrão do H.264 em 540p e 720p (nível 3.2) */
static void taxa_ajustar(st_encoder *e) {
    venc_taxa t = {.size = 0x20};
    venc_params p = {.size = 0x60};
    p.sub[2] = &t;
    int r = sceVencGetConfig(e->enc, &p);
    if (r < 0) {
        st_log("taxa de bits: GetConfig = 0x%08x", (uint32_t)r);
        return;
    }
    st_log("taxa de bits: alvo %u, pico %u (%u, QP %u/%u)", t.alvo, t.pico, t.media, t.qp_a, t.qp_b);
    if (!e->hevc) return;
    const uint32_t alvo = t.alvo >= 100000u ? ALVO_H264_BPS : ALVO_H264_BPS / 1000u; /* bit/s ou kbit/s */
    if (t.alvo == 0 || t.alvo >= alvo) return;
    t.alvo = t.media = alvo;
    t.pico = 2 * alvo;
    r = sceVencSetConfig(e->enc, &p);
    venc_taxa v = {.size = 0x20};
    p.sub[2] = &v;
    const int r2 = sceVencGetConfig(e->enc, &p);
    st_log("taxa de bits do H.265 -> %u: SetConfig = 0x%08x; agora alvo %u, pico %u (GetConfig 0x%08x)", alvo,
           (uint32_t)r, v.alvo, v.pico, (uint32_t)r2);
}

uint32_t st_enc_abrir(st_encoder **saida, int hevc, int baixa_latencia, int largura, int altura, int fps,
                      void (*retomado)(void *), void *ctx) {
    *saida = NULL;
    st_encoder *e = calloc(1, sizeof *e);
    if (!e) return ENOMEM;
    e->a.phys = e->b.phys = e->c.phys = e->quadro.phys = e->saida.phys = -1;
    e->largura = largura;
    e->hevc = hevc ? 1 : 0;
    e->altura = altura;
    uint32_t erro = 0;
    int r;

    if (g_retidos >= 2) {
        st_log("encoder não abre mais nesta partida: memória retida duas vezes");
        erro = ST_ERRO_MEMORIA;
        goto falhou;
    }

    /* 0. os módulos do sistema (uma vez) */
    erro = carregar_modulos();
    if (erro) goto falhou;

    /* 1. o recurso, pedido ao sistema */
    g_retomado = retomado;
    g_retomado_ctx = ctx;
    const uint32_t t0 = agora_ms();
    r = sceResourceArbitratorSetCallback(RECURSO_MANUAL_ENCODE, arb_callback, NULL);
    if (r < 0) {
        st_log("árbitro: SetCallback = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    e->arbitro = 1;
    const int antes = __atomic_load_n(&g_arb_resp_running, __ATOMIC_SEQ_CST);
    r = sceResourceArbitratorChangeState(RECURSO_MANUAL_ENCODE, "RUNNING", 0, (uint32_t)getpid());
    if (r < 0) {
        st_log("árbitro: ChangeState(RUNNING) = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    if (!arb_esperar(&g_arb_resp_running, antes, 5000)) {
        st_log("árbitro: sem resposta em 5 s");
        erro = ST_ERRO_SEM_RESPOSTA;
        goto falhou;
    }
    if (!g_arb_concedido) {
        st_log("árbitro: o sistema negou o encoder");
        erro = ST_ERRO_NEGADO;
        goto falhou;
    }
    st_log("árbitro: encoder concedido em %u ms", agora_ms() - t0);

    /* 2. configuração a partir do preset, como a captura do sistema faz */
    e->preset = (venc_preset){.size = 0x38, .codec = e->hevc ? 2u : 1u, .width = (uint32_t)largura, .height = (uint32_t)altura, .depth = 8,
                              .taxa = fps >= 60 ? 5994u : 2997u, .escala = baixa_latencia ? __atomic_load_n(&g_modo_uso, __ATOMIC_RELAXED) : 100u, .modo = 3,
                              .cota = RECURSO_MANUAL_ENCODE, .f28 = 1};
    e->c1.size = 0x38;
    e->c2.size = 0x10;
    e->c3.size = 0x20;
    e->cfg.size = 0x68;
    e->cfg.sub[0] = &e->c1;
    e->cfg.sub[1] = &e->c2;
    e->cfg.sub[2] = &e->c3;
    e->s1.size = e->hevc ? 0x28 : 0x18; /* o 1º bloco do início: H.264 só 0x18; H.265 de 0x18 a 0x28 */
    e->s2.size = e->s3.size = 0x10;
    e->st = (venc_start){.size = 0x20, .p1 = &e->s1, .p2 = &e->s2, .p3 = &e->s3};
    r = sceVencQueryPreset(&e->preset, &e->cfg, &e->st);
    if (r < 0) {
        st_log("QueryPreset(%dx%d, modo %u) = 0x%08x", largura, altura, e->preset.escala, (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    /* entrada NV12 em SDR, como a captura: passo alinhado a 256 e o par de formato 0x7a/0x6e */
    e->passo = ((uint32_t)largura + 0xffu) & ~0xffu;
    uint32_t *c3 = (uint32_t *)e->c3.b;
    c3[0] = 0x100;
    c3[1] = 0x7a;
    c3[2] = 0x6e;
    size_t bs_tam = (c3[3] + 15u) & ~(size_t)15;
    if (bs_tam == 0 || bs_tam > (32u << 20)) bs_tam = 4u << 20;

    if (e->hevc) {
        venc_header_hevc hdr = {.size = 0x1a0};
        r = sceVencQueryHeader(&e->cfg, &hdr);
        if (r >= 0) {
            cab_juntar(e, hdr.vps, hdr.vps_len);
            cab_juntar(e, hdr.sps, hdr.sps_len);
            cab_juntar(e, hdr.pps, hdr.pps_len);
        }
    } else {
        venc_header hdr = {.size = 0x118};
        r = sceVencQueryHeader(&e->cfg, &hdr);
        if (r >= 0) {
            cab_juntar(e, hdr.sps, hdr.sps_len);
            cab_juntar(e, hdr.pps, hdr.pps_len);
        }
    }
    if (r < 0) {
        st_log("QueryHeader = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }

    /* 3. memória */
    e->ma = (venc_block){.size = 0x18};
    e->mb = (venc_region){.size = 0x20};
    e->mc = (venc_region){.size = 0x20};
    e->mem = (venc_memory){.size = 0x20, .a = &e->ma, .b = &e->mb, .c = &e->mc};
    r = sceVencQueryMemorySize(&e->cfg, &e->mem);
    if (r < 0) {
        st_log("QueryMemorySize = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    const uint32_t altura_alinhada = ((uint32_t)altura + 63u) & ~63u;
    if (alocar(&e->a, e->ma.length) || alocar(&e->b, e->mb.length) || alocar(&e->c, e->mc.length) ||
        alocar(&e->quadro, (size_t)e->passo * altura_alinhada * 3 / 2) || alocar(&e->saida, bs_tam + sizeof e->cab)) {
        erro = ST_ERRO_MEMORIA;
        goto falhou;
    }
    e->ma.address = e->a.addr;
    e->ma.length = e->a.len;
    e->mb.address = e->b.addr;
    e->mb.length = e->b.len;
    e->mc.address = e->c.addr;
    e->mc.length = e->c.len;

    /* 4. encoder */
    r = sceVencCreateEncoder(&e->cfg, &e->mem, &e->enc);
    if (r < 0 || !e->enc) {
        st_log("CreateEncoder = 0x%08x", (uint32_t)r);
        erro = r < 0 ? (uint32_t)r : ST_ERRO_MEMORIA;
        e->enc = NULL;
        goto falhou;
    }
    r = sceVencStartEncode(e->enc, &e->st);
    if (r < 0) {
        st_log("StartEncode = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    e->iniciado = 1;
    e->reg = (venc_region){.size = 0x20, .length = e->quadro.len, .address = e->quadro.addr, .flag = 1};
    r = sceVencMapMemory(e->enc, &e->reg);
    if (r < 0) {
        st_log("MapMemory = 0x%08x", (uint32_t)r);
        erro = (uint32_t)r;
        goto falhou;
    }
    e->mapeado = 1;
    taxa_ajustar(e);
    st_log("encoder %s %dx%d a %d fps, modo %u, aberto em %u ms (memória %zu KiB)", e->hevc ? "H.265" : "H.264", largura, altura,
           fps >= 60 ? 60 : 30, e->preset.escala, agora_ms() - t0,
           (e->a.len + e->b.len + e->c.len + e->quadro.len + e->saida.len) >> 10);
    *saida = e;
    return 0;

falhou:
    st_enc_fechar(e);
    return erro ? erro : EIO;
}

void st_enc_pedir_chave(st_encoder *e) { e->pedir_chave = 1; }

void st_enc_quadro(st_encoder *e, uint8_t **y, uint8_t **uv, uint32_t *passo) {
    *y = e->quadro.addr;
    *uv = (uint8_t *)e->quadro.addr + (size_t)e->passo * (size_t)e->altura;
    *passo = e->passo;
}

uint32_t st_enc_codificar(st_encoder *e, const uint8_t **dados, uint32_t *tamanho, int *chave) {
    venc_frame fr = {.size = 0x20, .region = &e->reg, .width = (uint32_t)e->largura, .pitch = e->passo,
                     .height = (uint32_t)e->altura};
    int pedido = 0, r_pedido = 0;
    if (e->pedir_chave) { /* o aparelho perdeu a sequência: este quadro sai intra */
        e->pedir_chave = 0;
        venc_quadro_cfg qc = {.size = 0x10, .tipo = 1, .modo = 0};
        venc_params pc = {.size = 0x60};
        pc.sub[1] = &qc;
        r_pedido = sceVencSetConfig(e->enc, &pc);
        pedido = 1;
    }
    int r = sceVencSetDecodedFrame(e->enc, &fr);
    if (r < 0) return (uint32_t)r;
    /* a saída fica pronta em ~1 ms (960x540); consulta a cada 200 µs, no máximo meio segundo */
    for (int tentativas = 0; tentativas < 2500; tentativas++) {
        venc_stream bs = {.size = 0x18, .length = e->saida.len - sizeof e->cab, .address = e->saida.addr};
        venc_pic pic = {.size = 0x30};
        venc_pic2 pic2 = {.size = 0x10};
        venc_info info = {.size = 0x50, .pic = &pic, .pic2 = &pic2};
        venc_output o = {.size = 0x28, .stream = &bs, .info = &info};
        r = sceVencGetCoded(e->enc, &o);
        if ((uint32_t)r == VENC_AINDA_NAO) {
            sceKernelUsleep(200);
            continue;
        }
        if (r < 0 && (uint32_t)r != VENC_SAIDA_PARCIAL) {
            e->suspeito = 1;
            return (uint32_t)r;
        }
        uint32_t n = (uint32_t)bs.length;
        if (n == 0 || n > e->saida.len - sizeof e->cab) {
            e->suspeito = 1;
            return ST_ERRO_SAIDA;
        }
        uint8_t *p = e->saida.addr;
        uint32_t tipo;
        memcpy(&tipo, pic.b + 4, sizeof tipo);
        const int k = tipo == 1 || tem_idr(p, n, e->hevc);
        if (pedido && e->pedidos_logados < 8) {
            e->pedidos_logados++;
            st_log("quadro-chave pedido: SetConfig = 0x%08x; saiu %s (tipo %u, primeiro NAL %d, %u bytes)",
                   (uint32_t)r_pedido, k ? "chave" : "SEM chave", tipo, primeira_imagem(p, n, e->hevc), n);
        }
        /* quadro-chave sem os parâmetros (a Venc costuma mandar): o cabeçalho vai antes */
        if (k && e->cab_tam && !tem_parametros(p, n, e->hevc)) {
            memmove(p + e->cab_tam, p, n);
            memcpy(p, e->cab, e->cab_tam);
            n += e->cab_tam;
        }
        *dados = p;
        *tamanho = n;
        *chave = k;
        return 0;
    }
    e->suspeito = 1;
    return ST_ERRO_SAIDA;
}

void st_enc_fechar(st_encoder *e) {
    if (!e) return;
    int r, falhou = 0;
    if (e->mapeado && (r = sceVencUnmapMemory(e->enc, &e->reg)) < 0) {
        st_log("UnmapMemory = 0x%08x", (uint32_t)r);
        falhou = 1;
    }
    if (e->iniciado && (r = sceVencStopEncode(e->enc)) < 0) {
        st_log("StopEncode = 0x%08x", (uint32_t)r);
        falhou = 1;
    }
    if (e->enc && (r = sceVencDeleteEncoder(e->enc)) < 0) {
        st_log("DeleteEncoder = 0x%08x", (uint32_t)r);
        falhou = 1;
    }
    if (falhou || e->suspeito) {
        /* Sem prova de que o VCN parou: a memória que ele lê e escreve (registrada na sessão do kernel) não volta
         * ao sistema, senão o driver do jogo poderia reusar páginas que o hardware ainda grava. ~20 MB por vez,
         * só nesse caso raro; o encoder não abre de novo depois de duas retenções. */
        g_retidos++;
        st_log("memória do encoder retida (%zu KiB; %d retenção(ões))",
               (e->a.len + e->b.len + e->c.len + e->quadro.len + e->saida.len) >> 10, g_retidos);
    } else {
        liberar(&e->saida);
        liberar(&e->quadro);
        liberar(&e->c);
        liberar(&e->b);
        liberar(&e->a);
    }
    if (e->arbitro) {
        g_retomado = NULL;
        int respondeu = 0;
        for (int tentativa = 0; tentativa < 3 && !respondeu; tentativa++) {
            const int antes = __atomic_load_n(&g_arb_resp_outras, __ATOMIC_SEQ_CST);
            r = sceResourceArbitratorChangeState(RECURSO_MANUAL_ENCODE, "STOP", 0, (uint32_t)getpid());
            if (r < 0) {
                st_log("árbitro: ChangeState(STOP) = 0x%08x (tentativa %d)", (uint32_t)r, tentativa + 1);
                sceKernelUsleep(200000);
                continue;
            }
            respondeu = arb_esperar(&g_arb_resp_outras, antes, 2000);
        }
        r = sceResourceArbitratorClearCallback(RECURSO_MANUAL_ENCODE);
        st_log("árbitro: encoder devolvido%s (ClearCallback 0x%08x)", respondeu ? "" : ", sem resposta", (uint32_t)r);
    }
    g_retomado = NULL;
    free(e);
}
