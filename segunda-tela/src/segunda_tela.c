/* Segunda tela: servidor, estado e as duas threads (rede e encoder). Protocolo em PROTOCOLO.md.
 *
 * Thread da rede: abre o TCP numa porta efêmera (um título não pode escolher o número), anuncia jogo e porta por
 * broadcast UDP uma vez por segundo, aceita um aparelho, lê o OLA, pede a sessão à thread do encoder e espera o
 * encoder; concedido, manda BEMVINDO e fica lendo o toque e o ping até o aparelho sair ou sumir, o sistema pegar
 * o encoder de volta, a codificação falhar ou st_desligar. O TCHAU sai só depois de o encoder fechar. Um segundo
 * aparelho recebe TCHAU (motivo 4).
 * Thread do encoder: abre e fecha o encoder (sempre nela, do pedido ao árbitro até a devolução) e converte,
 * codifica e manda cada quadro entregue por st_enviar_quadro. Uma vaga de quadro: o encoder tira o quadro dela
 * antes de converter, então o jogo já entrega o próximo enquanto este é codificado; com a vaga cheia, o quadro
 * mais novo substitui o que esperava.
 *
 * Travas: g_mu guarda o estado da sessão e a vaga; g_envio, a escrita no socket do aparelho. Ninguém pega g_mu
 * segurando g_envio, ninguém chama o árbitro segurando g_mu, e os callbacks do jogo (liberar, toque, controle,
 * movimento, mudou) são chamados sem trava nenhuma. A vibração (st_vibrar) fica em g_mu_vib e acorda a thread da rede
 * por um pipe, que a manda. */
#include "segunda_tela.h"
#include "st_interno.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

enum { MSG_OLA = 1, MSG_BEMVINDO, MSG_VIDEO, MSG_TOQUE, MSG_ESTADO, MSG_PING, MSG_PONG, MSG_TCHAU, MSG_AUDIO, MSG_CONTROLE,
       MSG_MOVIMENTO, MSG_VIBRAR, MSG_PEDIR_CHAVE };
enum { TCHAU_DESLIGOU = 1, TCHAU_NEGADO, TCHAU_RETOMADO, TCHAU_OCUPADO, TCHAU_VERSAO, TCHAU_SAIU };
#define VERSAO 1
#define PORTA_PADRAO 9300          /* UDP do anúncio */
#define PRAZO_ENVIO_MS 1500        /* uma mensagem inteira; mais que isso, a rede não serve para vídeo ao vivo */
#define SILENCIO_MAX_US 5000000u   /* o aparelho que não manda nada (nem PONG) por 5 s sumiu */
#define ESPERA_RETOMADO_US 30000000u /* depois de o sistema pegar o encoder de volta, não pede antes disso */
#define FALHAS_PARA_DESISTIR 5     /* pedidos seguidos negados ou falhos: para de pedir até o próximo st_ligar */
#define AUDIO_TAXA 48000
#define AUDIO_BLOCO 480            /* amostras por canal num AUDIO: 10 ms */
#define AUDIO_ANEL 9600            /* 200 ms: com a rede parada, o mais velho sai */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_envio = PTHREAD_MUTEX_INITIALIZER; /* escrita no socket do aparelho */
static st_config_t g_cfg;
static char g_jogo[64];
enum { CODEC_H264 = 1, CODEC_H265 = 2 };     /* como no BEMVINDO; no OLA, o bit (codec - 1) */
#define OLA_PEDE_CHAVE 0x100u                 /* no campo codecs do OLA: o aparelho manda PEDIR_CHAVE */
static int g_codec_pref = CODEC_H264;        /* atômico: st_preferir_codec vale na próxima conexão */
static int g_codec_sessao = CODEC_H264;      /* sob g_mu: o da sessão que a thread do encoder vai abrir */
static int g_baixa_latencia_sessao;          /* sob g_mu: idem, o modo configurado da Venc (senão o 100, ver o OLA) */
static int g_ligada, g_parar, g_desligando;
static pthread_t g_t_rede, g_t_enc, g_t_audio;
static int g_escuta = -1, g_cliente = -1, g_anuncio = -1;
static uint16_t g_porta_tcp;              /* a efêmera que o sistema deu */
static uint32_t g_broadcast;              /* da sub-rede, ordem de rede; 0 = não sabido */
static volatile st_estado_t g_estado = ST_DESLIGADA;
static volatile uint32_t g_erro;
static uint64_t g_quadros, g_bytes, g_ligada_em;
static char g_aparelho[33]; /* nome do aparelho conectado (do OLA); sob g_mu */

/* sessão: a rede pede, o encoder abre (resultado 1 ok, -1 falhou) e fecha. Sob g_mu. */
static int g_pedida, g_aberta, g_resultado, g_retomado, g_falha_envio, g_falha_cod, g_bemvindo;
/* insistência no encoder (só a thread da rede mexe): espera até, pedidos falhos seguidos, desistiu */
static uint64_t g_espera_ate;
static int g_falhas_seguidas, g_desistiu;
/* a conexão quebrou numa escrita (sob g_envio): nada mais é escrito nela, para o framing não se misturar */
static int g_quebrada;

/* som: o jogo põe no anel (st_enviar_audio), a thread do áudio manda em blocos. g_audio_on só com BEMVINDO enviado;
 * a sessão desliga e espera o envio em curso acabar antes do TCHAU. Anel e estado sob g_mu_audio. */
static pthread_mutex_t g_mu_audio = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv_audio = PTHREAD_COND_INITIALIZER;
static int g_audio_on, g_audio_em_envio, g_audio_cliente = -1;
static int16_t g_anel[AUDIO_ANEL * 2];
static uint32_t g_anel_ini, g_anel_n; /* em amostras estéreo */
static uint32_t g_audio_numero;

/* o quadro entregue e ainda não codificado */
static struct {
    const void *px;
    uint64_t capturado; /* quando o jogo produziu a imagem (µs, CLOCK_MONOTONIC) */
    int w, h, passo, bgra;
    void (*liberar)(void *);
    void *ctx;
    int cheio;
} g_q;

/* ---- registro ---- */
void st_log(const char *fmt, ...) {
    char linha[400];
    int n = snprintf(linha, sizeof linha, "[segunda-tela] ");
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(linha + n, sizeof linha - (size_t)n, fmt, ap);
    va_end(ap);
    if (g_cfg.registro)
        g_cfg.registro(linha, g_cfg.ctx);
    else
        fprintf(stderr, "%s\n", linha);
}

static uint64_t agora_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

static void mudar_estado(st_estado_t e) {
    if (g_estado == e) return;
    g_estado = e;
    st_log("estado: %s", st_descrever(e));
    if (g_cfg.mudou) g_cfg.mudou(e, g_cfg.ctx);
}

static int ler_flag(const int *f) { return __atomic_load_n(f, __ATOMIC_RELAXED); }

/* ---- mensagens ---- */
static void le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void le64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

/* ---- CONTROLE: o controle pareado no aparelho é o GamePad (g_cfg.controle). Mede também o atraso de entrada, do
 * aperto (relógio do aparelho passado ao do PS5) à chegada, num resumo a cada 10 s. Só a thread da rede mexe aqui. */
#define CONTROLE_AMOSTRAS 1024
#define CONTROLE_RESUMO_US 10000000u
#define CONTROLE_LOG_BOTOES 40 /* as primeiras mudanças de botão de cada sessão vão ao registro (conferir o mapa) */
static struct {
    int64_t total[CONTROLE_AMOSTRAS], rede[CONTROLE_AMOSTRAS], aparelho[CONTROLE_AMOSTRAS];
    uint32_t n, mensagens, sem_relogio, botoes, mudancas;
    uint64_t desde;
} g_ctl;

static void controle_zerar(void) { memset(&g_ctl, 0, sizeof g_ctl); }

static int cmp_i64(const void *a, const void *b) {
    const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* média, p95 e pior de n amostras em µs (ordena o vetor) */
static void controle_resumo(int64_t *v, uint32_t n, double *media, double *p95, double *pior) {
    int64_t soma = 0;
    for (uint32_t i = 0; i < n; i++) soma += v[i];
    qsort(v, n, sizeof *v, cmp_i64);
    *media = (double)soma / n / 1000.0;
    *p95 = v[(n * 95) / 100 < n ? (n * 95) / 100 : n - 1] / 1000.0;
    *pior = v[n - 1] / 1000.0;
}

/* ---- MOVIMENTO: o giroscópio do GamePad, vindo do aparelho (g_cfg.movimento). Só a thread da rede mexe aqui. */
#define MOVIMENTO_AMOSTRAS 16 /* por mensagem */
#define MOVIMENTO_AMOSTRA 32  /* u64 instante, f32 giro[3], f32 acel[3] */
static struct {
    uint64_t amostras, desde;
    int avisou_formato;
} g_mov;

static void movimento_chegou(const uint8_t *m, uint32_t lido) {
    const uint32_t n = rd16(m);
    if (n == 0 || n > MOVIMENTO_AMOSTRAS || lido < 8 + n * MOVIMENTO_AMOSTRA) {
        if (!g_mov.avisou_formato++) st_log("movimento: mensagem com %u amostras em %u bytes, ignorada", n, lido);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *p = m + 8 + i * MOVIMENTO_AMOSTRA;
        float giro[3], acel[3];
        memcpy(giro, p + 8, sizeof giro); /* little-endian dos dois lados */
        memcpy(acel, p + 20, sizeof acel);
        if (!g_mov.amostras++) {
            g_mov.desde = agora_us();
            st_log("movimento: chegando do aparelho (giro %.2f %.2f %.2f rad/s, acel %.1f %.1f %.1f m/s2)", giro[0], giro[1],
                   giro[2], acel[0], acel[1], acel[2]);
        }
        if (g_cfg.movimento) g_cfg.movimento(rd64(p), giro, acel, g_cfg.ctx);
    }
}

static void movimento_fim(void) {
    if (g_mov.amostras) {
        const double s = (double)(agora_us() - g_mov.desde) / 1e6;
        st_log("movimento: %llu amostras (%.0f por segundo)", (unsigned long long)g_mov.amostras,
               s > 0 ? (double)g_mov.amostras / s : 0.0);
    }
    memset(&g_mov, 0, sizeof g_mov);
}

static int enviar(int fd, uint8_t tipo, uint8_t flags, const void *a, uint32_t na, const void *b, uint32_t nb);

/* ---- PEDIR_CHAVE: o aparelho perdeu a sequência (decodificador reiniciado, quadros descartados). A thread da rede
 * marca; a do encoder faz o próximo quadro sair chave. Todo pedido conta (o aparelho repete enquanto a chave não chega,
 * uns 5 por segundo): vários entre dois quadros viram um só, pelo próprio flag. */
static int g_pedir_chave;         /* atômico */
static uint32_t g_chaves_pedidas;  /* só a thread da rede: na sessão */

static void chave_pedida(void) {
    g_chaves_pedidas++;
    __atomic_store_n(&g_pedir_chave, 1, __ATOMIC_RELEASE);
}

void st_pedir_chave(void) { __atomic_store_n(&g_pedir_chave, 1, __ATOMIC_RELEASE); }

/* ---- VIBRAR: o pedido mais novo espera aqui; o pipe acorda a thread da rede, que o manda */
#define VIBRAR_TAMANHO 20 /* u8 bits, u8[3], u8 padrão[16] (os 120 bits nos 15 primeiros) */
#define VIBRAR_BITS 120
static pthread_mutex_t g_mu_vib = PTHREAD_MUTEX_INITIALIZER;
static uint8_t g_vib[VIBRAR_TAMANHO];
static int g_vib_pendente, g_vib_sessao; /* sob g_mu_vib; g_vib_sessao: há aparelho para receber */
static int g_acorda[2] = {-1, -1};       /* pipe: st_vibrar escreve, a thread da rede lê; aberto uma vez só */
static uint64_t g_vib_pedidos;           /* só a thread da rede: VIBRAR enviados na sessão */

static void acordar_preparar(void) {
    if (g_acorda[0] >= 0) return;
    if (pipe(g_acorda) != 0) {
        st_log("vibração: sem pipe (%s); o pedido espera a próxima volta da rede (até 100 ms)", strerror(errno));
        g_acorda[0] = g_acorda[1] = -1;
        return;
    }
    for (int i = 0; i < 2; i++) fcntl(g_acorda[i], F_SETFL, fcntl(g_acorda[i], F_GETFL) | O_NONBLOCK);
}

static void vibrar_sessao(int ligada) {
    pthread_mutex_lock(&g_mu_vib);
    g_vib_sessao = ligada;
    g_vib_pendente = 0;
    pthread_mutex_unlock(&g_mu_vib);
    if (g_acorda[0] >= 0) { /* acordadas velhas não contam */
        uint8_t lixo[64];
        while (read(g_acorda[0], lixo, sizeof lixo) > 0) {
        }
    }
    g_vib_pedidos = 0;
}

void st_vibrar(const uint8_t *padrao, int bits) {
    if (!padrao || bits < 0) bits = 0;
    if (bits > VIBRAR_BITS) bits = VIBRAR_BITS;
    pthread_mutex_lock(&g_mu_vib);
    const int sessao = g_vib_sessao;
    if (sessao) {
        memset(g_vib, 0, sizeof g_vib);
        g_vib[0] = (uint8_t)bits;
        if (bits) memcpy(g_vib + 4, padrao, (size_t)(bits + 7) / 8);
        g_vib_pendente = 1;
    }
    pthread_mutex_unlock(&g_mu_vib);
    if (sessao && g_acorda[1] >= 0) {
        const uint8_t um = 1;
        (void)!write(g_acorda[1], &um, 1); /* cheio (EAGAIN): já está acordada */
    }
}

/* thread da rede: manda o pedido que esperava, se houver */
static void vibrar_enviar(int c) {
    if (g_acorda[0] >= 0) {
        uint8_t lixo[64];
        while (read(g_acorda[0], lixo, sizeof lixo) > 0) {
        }
    }
    uint8_t v[VIBRAR_TAMANHO];
    pthread_mutex_lock(&g_mu_vib);
    const int pendente = g_vib_pendente;
    if (pendente) memcpy(v, g_vib, sizeof v);
    g_vib_pendente = 0;
    pthread_mutex_unlock(&g_mu_vib);
    if (!pendente) return;
    if (!g_vib_pedidos++) st_log("vibração: primeiro pedido ao aparelho (%u bits)", v[0]);
    enviar(c, MSG_VIBRAR, 0, v, sizeof v, NULL, 0);
}

/* a cada 10 s com mensagens: do aperto à chegada (aparelho + rede), e as duas partes */
static void controle_registrar(uint64_t agora, int forcar) {
    if (!g_ctl.mensagens || (!forcar && agora - g_ctl.desde < CONTROLE_RESUMO_US)) return;
    if (g_ctl.n) {
        double tm, tp, tw, rm, rp, rw, am, ap, aw;
        controle_resumo(g_ctl.total, g_ctl.n, &tm, &tp, &tw);
        controle_resumo(g_ctl.rede, g_ctl.n, &rm, &rp, &rw);
        controle_resumo(g_ctl.aparelho, g_ctl.n, &am, &ap, &aw);
        st_log("controle: %u mensagens; do aperto à chegada %.1f ms (p95 %.1f, pior %.1f) = no aparelho %.1f (p95 %.1f) "
               "+ rede %.1f (p95 %.1f, pior %.1f)", g_ctl.mensagens, tm, tp, tw, am, ap, rm, rp, rw);
    } else {
        st_log("controle: %u mensagens, sem o relógio acertado ainda", g_ctl.mensagens);
    }
    g_ctl.n = g_ctl.mensagens = g_ctl.sem_relogio = 0;
    g_ctl.desde = agora;
}

static void controle_chegou(const uint8_t *m, uint64_t chegada) {
    const uint32_t botoes = rd32(m + 4);
    const uint64_t evento = rd64(m + 16), envio = rd64(m + 24);
    if (!g_ctl.mensagens && !g_ctl.n) g_ctl.desde = chegada;
    g_ctl.mensagens++;
    if (evento && envio && g_ctl.n < CONTROLE_AMOSTRAS) {
        g_ctl.total[g_ctl.n] = (int64_t)(chegada - evento);
        g_ctl.rede[g_ctl.n] = (int64_t)(chegada - envio);
        g_ctl.aparelho[g_ctl.n] = (int64_t)(envio - evento);
        g_ctl.n++;
    } else if (!evento) {
        g_ctl.sem_relogio++;
    }
    if (botoes != g_ctl.botoes) {
        if (g_ctl.mudancas++ < CONTROLE_LOG_BOTOES)
            st_log("controle: botões 0x%05X, analógicos %d %d %d %d", botoes, (int16_t)rd16(m + 8),
                   (int16_t)rd16(m + 10), (int16_t)rd16(m + 12), (int16_t)rd16(m + 14));
        g_ctl.botoes = botoes;
    }
    if (g_cfg.controle)
        g_cfg.controle(botoes, (int16_t)rd16(m + 8), (int16_t)rd16(m + 10), (int16_t)rd16(m + 12), (int16_t)rd16(m + 14),
                       g_cfg.ctx);
}

/* Escreve todas as partes num prazo total, sem bloquear: com a rede lenta, a thread não fica presa num send (ela
 * ainda precisa atender o sistema pedindo o encoder de volta e o st_desligar, por isso "interromper").
 * Devolve 0, -1 (falhou ou estourou o prazo: a conexão não serve mais) ou NAO_ENVIADO (interrompida antes do primeiro
 * byte: nada saiu e a conexão segue inteira, para o TCHAU que vem depois). Mensagem começada vai até o fim (ou até o
 * prazo): parar no meio quebraria o enquadramento. */
#define NAO_ENVIADO (-2)
/* prazo para ler uma mensagem inteira do aparelho (OLA, TOQUE, PING...) */
#define PRAZO_MENSAGEM_US 3000000u
static int escrever_partes(int fd, struct iovec *iov, int n, int interromper, int prazo_ms) {
    const uint64_t limite = agora_us() + (uint64_t)prazo_ms * 1000u;
    int comecou = 0;
    while (n > 0) {
        if (interromper && !comecou && (ler_flag(&g_parar) || ler_flag(&g_retomado))) return NAO_ENVIADO;
        struct msghdr m = {.msg_iov = iov, .msg_iovlen = n};
        const ssize_t r = sendmsg(fd, &m, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) return -1;
            const uint64_t agora = agora_us();
            if (agora >= limite) {
                errno = ETIMEDOUT;
                return -1;
            }
            struct pollfd pf = {.fd = fd, .events = POLLOUT};
            const uint64_t resta_ms = (limite - agora) / 1000u;
            poll(&pf, 1, resta_ms < 50 ? (int)resta_ms + 1 : 50);
            continue;
        }
        if (r > 0) comecou = 1;
        size_t k = (size_t)r;
        while (n > 0 && k >= iov->iov_len) {
            k -= iov->iov_len;
            iov++;
            n--;
        }
        if (n > 0) {
            iov->iov_base = (uint8_t *)iov->iov_base + k;
            iov->iov_len -= k;
        }
    }
    return 0;
}

/* cabeçalho + conteúdo (em até duas partes), atômico em relação às outras threads. Uma falha (mesmo depois de
 * escrever parte da mensagem) quebra a conexão: nada mais sai nela e a sessão termina. Interrompida antes de
 * começar (st_desligar, encoder retomado), devolve -1 sem quebrar: a sessão ainda manda o TCHAU com o motivo. */
static int enviar(int fd, uint8_t tipo, uint8_t flags, const void *a, uint32_t na, const void *b, uint32_t nb) {
    uint8_t cab[8] = {tipo, flags, 0, 0};
    le32(cab + 4, na + nb);
    struct iovec iov[3] = {{cab, 8}};
    int n = 1;
    if (na) iov[n++] = (struct iovec){(void *)(uintptr_t)a, na};
    if (nb) iov[n++] = (struct iovec){(void *)(uintptr_t)b, nb};
    pthread_mutex_lock(&g_envio);
    int r = g_quebrada ? -1 : escrever_partes(fd, iov, n, 1, PRAZO_ENVIO_MS);
    if (r == NAO_ENVIADO) {
        pthread_mutex_unlock(&g_envio);
        return -1;
    }
    const int quebrou = r && !g_quebrada;
    if (r) g_quebrada = 1;
    pthread_mutex_unlock(&g_envio);
    if (quebrou) {
        if (!ler_flag(&g_parar) && !ler_flag(&g_retomado)) st_log("envio falhou: %s", strerror(errno));
        pthread_mutex_lock(&g_mu);
        g_falha_envio = 1;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
    return r;
}

/* TCHAU numa conexão que nunca foi de sessão (recusa) ou cuja sessão já terminou: escreve direto, sem mexer na
 * sessão, mesmo com st_desligar ou o encoder retomado (é justamente o aviso disso), num prazo curto */
static void tchau_avulso(int fd, uint8_t motivo, uint32_t erro) {
    uint8_t m[16] = {MSG_TCHAU, 0, 0, 0, 8, 0, 0, 0, motivo};
    le32(m + 12, erro);
    struct iovec iov = {m, sizeof m};
    escrever_partes(fd, &iov, 1, 0, 300);
}

/* Lê n bytes até o instante limite (agora_us): o prazo é da mensagem inteira, não de cada pedaço, para um aparelho
 * que manda um byte por vez não prender a thread da rede (e com ela o st_desligar e a saída do jogo). */
static int ler_tudo(int fd, void *p, size_t n, uint64_t limite) {
    uint8_t *b = p;
    while (n) {
        if (ler_flag(&g_parar)) return -1;
        const uint64_t agora = agora_us();
        if (agora >= limite) return -1;
        const uint64_t resta_ms = (limite - agora) / 1000u;
        struct pollfd pf = {.fd = fd, .events = POLLIN};
        int r = poll(&pf, 1, resta_ms < 100 ? (int)resta_ms + 1 : 100);
        if (r == 0) continue;
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return -1;
        ssize_t k = recv(fd, b, n, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        b += k;
        n -= (size_t)k;
    }
    return 0;
}

/* ---- rede ---- */
/* o IP do console; broadcast != NULL também dá o da sub-rede (só a thread da rede pede, sem corrida) */
static void endereco_local(char *texto, size_t tam, uint32_t *broadcast) {
    texto[0] = 0;
    struct ifaddrs *lista = NULL;
    if (getifaddrs(&lista) != 0) return;
    for (struct ifaddrs *i = lista; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK)) continue;
        const struct sockaddr_in *a = (const struct sockaddr_in *)(const void *)i->ifa_addr;
        const uint32_t ip = ntohl(a->sin_addr.s_addr);
        if (ip == 0 || (ip >> 24) == 127 || (ip >> 16) == 0xa9fe) continue; /* 0, loopback, link-local */
        inet_ntop(AF_INET, &a->sin_addr, texto, (socklen_t)tam);
        const struct sockaddr_in *bc = (const struct sockaddr_in *)(const void *)i->ifa_broadaddr;
        const struct sockaddr_in *mascara = (const struct sockaddr_in *)(const void *)i->ifa_netmask;
        if (broadcast && (i->ifa_flags & IFF_BROADCAST) && bc && bc->sin_family == AF_INET)
            *broadcast = bc->sin_addr.s_addr;
        else if (broadcast && mascara)
            *broadcast = a->sin_addr.s_addr | ~mascara->sin_addr.s_addr;
        break;
    }
    freeifaddrs(lista);
}

int sceNetInit(void); /* a libSceNet: um jogo a inicia antes de usar a rede */

/* O TCP numa porta efêmera, com listen. Num título o bind numa porta de número fixo dá EACCES (TCP e UDP, com ou sem
 * sceNetInit, pelo socket() comum ou pela libSceNet); na porta 0 o sistema escolhe uma e funciona (medido em 19/12/2026).
 * A escuta é bloqueante (o accept só roda depois do poll): o socket aceito herda isso, e o envio usa MSG_DONTWAIT. */
static int abrir_escuta(void) {
    static int rede_iniciada, ultimo_erro;
    if (!rede_iniciada) {
        sceNetInit(); /* já iniciada pelo jogo: devolve erro e segue valendo */
        rede_iniciada = 1;
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_len = sizeof a;
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    socklen_t n = sizeof a;
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 2) || getsockname(s, (struct sockaddr *)&a, &n)) {
        const int e = errno;
        if (e != ultimo_erro) st_log("porta TCP: %s (tentando a cada 2 s)", strerror(e));
        ultimo_erro = e;
        close(s);
        return -1;
    }
    ultimo_erro = 0;
    g_porta_tcp = ntohs(a.sin_port);
    return s;
}

/* ANUNCIO (PROTOCOLO.md): jogo, porta TCP e tamanho do vídeo, por broadcast UDP, no máximo uma vez por segundo */
static void anunciar(void) {
    static uint64_t ultimo;
    static int avisou;
    const uint64_t agora = agora_us();
    if (g_escuta < 0 || agora - ultimo < 1000000u) return;
    ultimo = agora;
    if (g_anuncio < 0) {
        g_anuncio = socket(AF_INET, SOCK_DGRAM, 0);
        if (g_anuncio < 0) return;
        int um = 1;
        setsockopt(g_anuncio, SOL_SOCKET, SO_BROADCAST, &um, sizeof um);
    }
    uint8_t m[80] = {'S', 'T', 'L', 'A'};
    le16(m + 4, VERSAO);
    le16(m + 6, g_porta_tcp);
    le16(m + 8, g_cfg.largura);
    le16(m + 10, g_cfg.altura);
    le16(m + 12, g_cliente >= 0 ? 1 : 0); /* ocupado */
    snprintf((char *)m + 16, 64, "%s", g_jogo);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_len = sizeof a;
    a.sin_family = AF_INET;
    a.sin_port = htons(g_cfg.porta);
    a.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    if (sendto(g_anuncio, m, sizeof m, 0, (struct sockaddr *)&a, sizeof a) < 0 && !avisou) {
        st_log("anúncio: %s", strerror(errno));
        avisou = 1;
    }
    if (g_broadcast && g_broadcast != htonl(INADDR_BROADCAST)) { /* roteador que não repassa o 255.255.255.255 */
        a.sin_addr.s_addr = g_broadcast;
        sendto(g_anuncio, m, sizeof m, 0, (struct sockaddr *)&a, sizeof a);
    }
}

static void preparar_socket(int c) {
    int um = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &um, sizeof um);
    /* o aparelho some no meio de um envio: erro no send, nunca SIGPIPE (derrubaria o jogo); MSG_NOSIGNAL também */
    setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &um, sizeof um);
}

/* recusa quem chegar enquanto um aparelho está conectado */
static void recusar_outro(int escuta) {
    struct pollfd pf = {.fd = escuta, .events = POLLIN};
    if (poll(&pf, 1, 0) != 1) return;
    int c = accept(escuta, NULL, NULL);
    if (c < 0) return;
    preparar_socket(c);
    tchau_avulso(c, TCHAU_OCUPADO, 0);
    close(c);
    st_log("outro aparelho tentou conectar: recusado");
}

/* um pedido do encoder negado ou falho: espera crescente (10, 20, 40, 60 s) e, depois de várias, desiste */
static void contar_falha(void) {
    g_falhas_seguidas++;
    uint64_t espera = 10000000u << (g_falhas_seguidas > 3 ? 3 : g_falhas_seguidas - 1);
    if (espera > 60000000u) espera = 60000000u;
    g_espera_ate = agora_us() + espera;
    if (g_falhas_seguidas >= FALHAS_PARA_DESISTIR) {
        g_desistiu = 1;
        st_log("o encoder falhou %d vezes seguidas: não peço mais até a segunda tela ser religada", g_falhas_seguidas);
    } else {
        st_log("o próximo pedido do encoder só daqui a %u s", (unsigned)(espera / 1000000u));
    }
}

/* uma sessão com o aparelho já aceito */
static void sessao(int c, const char *quem) {
    uint8_t cab[8], ola[44], lixo[256];
    const uint64_t prazo_ola = agora_us() + PRAZO_MENSAGEM_US;
    if (ler_tudo(c, cab, 8, prazo_ola) || cab[0] != MSG_OLA || rd32(cab + 4) < 12 || rd32(cab + 4) > 4096) {
        st_log("%s: não mandou OLA", quem);
        return;
    }
    const uint32_t n = rd32(cab + 4);
    memset(ola, 0, sizeof ola);
    if (ler_tudo(c, ola, n < sizeof ola ? n : sizeof ola, prazo_ola)) return;
    for (uint32_t resto = n > sizeof ola ? n - (uint32_t)sizeof ola : 0; resto;) {
        uint32_t k = resto < sizeof lixo ? resto : (uint32_t)sizeof lixo;
        if (ler_tudo(c, lixo, k, prazo_ola)) return;
        resto -= k;
    }
    if (rd16(ola) != VERSAO) {
        st_log("%s: versão %u não suportada", quem, rd16(ola));
        tchau_avulso(c, TCHAU_VERSAO, rd16(ola));
        return;
    }
    char nome[33] = {0};
    memcpy(nome, ola + 12, 32);
    for (char *p = nome; *p; p++)
        if ((unsigned char)*p < 0x20) *p = ' '; /* vai para o menu do jogo: nada de controle */
    st_log("%s conectou: \"%s\", tela %ux%u", quem, nome, rd16(ola + 2), rd16(ola + 4));
    /* o codec: o preferido, se o aparelho decodifica (campo codecs do OLA; 0 = app antigo, só H.264) */
    const int quer_h265 = __atomic_load_n(&g_codec_pref, __ATOMIC_RELAXED) == CODEC_H265;
    const int codec = quer_h265 && (rd16(ola + 6) & (1u << (CODEC_H265 - 1))) ? CODEC_H265 : CODEC_H264;
    if (quer_h265 && codec != CODEC_H265) st_log("%s não decodifica H.265: vai em H.264", quem);
    /* o modo de baixa latência da Venc não manda quadro-chave sozinho: só para quem pede (bit 8 do campo codecs) e no
     * H.265, o único em que o pedido foi provado no aparelho; os outros ficam no 100, com quadro-chave periódico */
    const int pede_chave = (rd16(ola + 6) & OLA_PEDE_CHAVE) != 0;
    const int baixa_latencia = pede_chave && codec == CODEC_H265;
    if (!pede_chave) st_log("%s não pede quadro-chave (app antigo): Venc no modo 100", quem);

    /* recusado de cara: o sistema negou ou pegou o encoder há pouco (cada pedido para a gravação de fundo do
     * sistema, e um CreateEncoder falho deixa descritores abertos), ou desistimos */
    if (g_desistiu || agora_us() < g_espera_ate) {
        st_log("%s: encoder indisponível por enquanto", quem);
        tchau_avulso(c, TCHAU_NEGADO, g_erro);
        return;
    }

    /* o encoder, pedido à thread dele */
    mudar_estado(ST_CONECTANDO);
    pthread_mutex_lock(&g_envio);
    g_quebrada = 0;
    pthread_mutex_unlock(&g_envio);
    pthread_mutex_lock(&g_mu);
    g_cliente = c;
    memcpy(g_aparelho, nome, sizeof g_aparelho);
    g_codec_sessao = codec;
    g_baixa_latencia_sessao = baixa_latencia;
    g_falha_envio = g_falha_cod = g_retomado = g_resultado = g_bemvindo = 0;
    g_quadros = g_bytes = 0;
    g_pedida = 1;
    pthread_cond_broadcast(&g_cv);
    while (!g_resultado && !g_parar) pthread_cond_wait(&g_cv, &g_mu);
    const int ok = g_resultado > 0 && !g_parar;
    pthread_mutex_unlock(&g_mu);

    uint8_t motivo = 0; /* o TCHAU que sai depois de o encoder fechar; 0 = nenhum */
    st_estado_t depois = ST_ESPERANDO;
    if (!ok) {
        if (g_parar) {
            motivo = TCHAU_DESLIGOU;
        } else {
            motivo = TCHAU_NEGADO;
            depois = ST_SEM_ENCODER;
            contar_falha();
        }
    } else {
        /* g_falhas_seguidas só zera com o primeiro VIDEO enviado (abaixo): um encoder que abre e falha no primeiro
         * quadro continua contando para a desistência */
        int zerou_falhas = 0;
        uint8_t bv[76] = {0};
        le16(bv, VERSAO);
        le16(bv + 2, (uint16_t)codec);
        le16(bv + 4, g_cfg.largura);
        le16(bv + 6, g_cfg.altura);
        le16(bv + 8, g_cfg.fps);
        le16(bv + 10, g_cfg.audio ? 1 : 0);
        snprintf((char *)bv + 12, 64, "%s", g_jogo);
        if (enviar(c, MSG_BEMVINDO, 0, bv, sizeof bv, NULL, 0) == 0) {
            pthread_mutex_lock(&g_mu);
            g_bemvindo = 1; /* só agora o encoder aceita quadro: nenhum VIDEO antes do BEMVINDO */
            pthread_mutex_unlock(&g_mu);
            if (g_cfg.audio) {
                pthread_mutex_lock(&g_mu_audio);
                g_anel_ini = g_anel_n = 0;
                g_audio_numero = 0;
                g_audio_cliente = c;
                __atomic_store_n(&g_audio_on, 1, __ATOMIC_RELEASE);
                pthread_mutex_unlock(&g_mu_audio);
            }
            mudar_estado(ST_TRANSMITINDO);
        }

        /* toque e ping até o aparelho sair ou sumir, o sistema pegar o encoder, a codificação falhar ou st_desligar */
        int apertado = 0;
        uint64_t ultimo_toque = 0, ultima_msg = agora_us(), ultimo_ping = 0;
        controle_zerar();
        movimento_fim();
        vibrar_sessao(1);
        g_chaves_pedidas = 0;
        __atomic_store_n(&g_pedir_chave, 0, __ATOMIC_RELEASE);
        for (;;) {
            pthread_mutex_lock(&g_mu);
            const int parar = g_parar, retomado = g_retomado, falha_cod = g_falha_cod, falha_envio = g_falha_envio;
            const uint64_t quadros_enviados = g_quadros;
            pthread_mutex_unlock(&g_mu);
            if (!zerou_falhas && quadros_enviados > 0) {
                g_falhas_seguidas = 0;
                zerou_falhas = 1;
            }
            if (retomado) {
                motivo = TCHAU_RETOMADO;
                depois = ST_ENCODER_RETOMADO;
                g_espera_ate = agora_us() + ESPERA_RETOMADO_US;
                break;
            }
            if (falha_cod) {
                motivo = TCHAU_NEGADO;
                depois = ST_SEM_ENCODER;
                contar_falha();
                break;
            }
            if (parar) {
                motivo = TCHAU_DESLIGOU;
                break;
            }
            if (falha_envio) break; /* a conexão quebrou: não há como mandar TCHAU */
            const uint64_t agora = agora_us();
            if (agora - ultima_msg > SILENCIO_MAX_US) {
                st_log("%s: nenhuma mensagem em %u s, sumiu", quem, SILENCIO_MAX_US / 1000000u);
                break;
            }
            if (agora - ultimo_ping >= 1000000u) { /* o aparelho responde PONG: é o sinal de vida dele */
                uint8_t p[8];
                le64(p, agora);
                if (enviar(c, MSG_PING, 0, p, sizeof p, NULL, 0)) continue;
                ultimo_ping = agora;
            }
            recusar_outro(g_escuta);
            anunciar();
            if (apertado && agora - ultimo_toque > 1000000u) { /* o aparelho parou de mandar o toque: solta */
                apertado = 0;
                if (g_cfg.toque) g_cfg.toque(0, 0, 0, g_cfg.ctx);
            }
            /* o aparelho manda algo, ou o jogo pediu vibração (o pipe acorda; sem ele, a cada volta) */
            struct pollfd pf[2] = {{.fd = c, .events = POLLIN}, {.fd = g_acorda[0], .events = POLLIN}};
            const int r = poll(pf, g_acorda[0] >= 0 ? 2 : 1, 100);
            if (r < 0) break;
            vibrar_enviar(c);
            if (r == 0 || !pf[0].revents) continue;
            const uint64_t prazo_msg = agora_us() + PRAZO_MENSAGEM_US;
            if (ler_tudo(c, cab, 8, prazo_msg)) break;
            const uint32_t tam = rd32(cab + 4);
            if (tam > (16u << 20)) break; /* tamanho absurdo: o framing se perdeu */
            uint8_t m[8 + MOVIMENTO_AMOSTRAS * MOVIMENTO_AMOSTRA]; /* a maior que se lê inteira: MOVIMENTO */
            uint32_t lido = tam < sizeof m ? tam : (uint32_t)sizeof m;
            if (ler_tudo(c, m, lido, prazo_msg)) break;
            int ok_resto = 1;
            for (uint32_t resto = tam - lido; resto && ok_resto;) { /* tipo desconhecido ou maior: pula */
                uint32_t k = resto < sizeof lixo ? resto : (uint32_t)sizeof lixo;
                ok_resto = ler_tudo(c, lixo, k, prazo_msg) == 0;
                resto -= k;
            }
            if (!ok_resto) break;
            ultima_msg = agora_us();
            if (cab[0] == MSG_TOQUE && lido >= 4) {
                apertado = cab[1] & 1;
                ultimo_toque = ultima_msg;
                if (g_cfg.toque) g_cfg.toque(apertado, rd16(m) / 65535.0f, rd16(m + 2) / 65535.0f, g_cfg.ctx);
            } else if (cab[0] == MSG_CONTROLE && lido >= 32) {
                controle_chegou(m, ultima_msg);
                controle_registrar(ultima_msg, 0);
            } else if (cab[0] == MSG_MOVIMENTO && lido >= 8) {
                movimento_chegou(m, lido);
            } else if (cab[0] == MSG_PEDIR_CHAVE) {
                chave_pedida();
            } else if (cab[0] == MSG_PING) {
                enviar(c, MSG_PONG, 0, m, lido, NULL, 0);
            } else if (cab[0] == MSG_TCHAU) {
                break;
            }
        }
        if (apertado && g_cfg.toque) g_cfg.toque(0, 0, 0, g_cfg.ctx);
        if (g_cfg.controle) g_cfg.controle(0, 0, 0, 0, 0, g_cfg.ctx); /* o aparelho saiu: nada fica apertado */
        controle_registrar(agora_us(), 1);
        movimento_fim();
        if (g_vib_pedidos) st_log("vibração: %llu pedidos ao aparelho", (unsigned long long)g_vib_pedidos);
        if (g_chaves_pedidas) st_log("o aparelho pediu %u quadros-chave", g_chaves_pedidas);
        vibrar_sessao(0);
        st_log("%s saiu (%llu quadros, %llu KiB)", quem, (unsigned long long)g_quadros, (unsigned long long)(g_bytes >> 10));
    }

    /* o som para (e o bloco em envio termina), fecha o encoder (na thread dele) e só então o TCHAU: nenhum VIDEO nem
     * AUDIO sai depois dele, e ninguém mais escreve no socket junto com ele */
    pthread_mutex_lock(&g_mu_audio);
    __atomic_store_n(&g_audio_on, 0, __ATOMIC_RELEASE);
    while (g_audio_em_envio) pthread_cond_wait(&g_cv_audio, &g_mu_audio);
    g_audio_cliente = -1;
    g_anel_n = 0;
    pthread_mutex_unlock(&g_mu_audio);
    pthread_mutex_lock(&g_mu);
    g_bemvindo = 0;
    g_pedida = 0;
    pthread_cond_broadcast(&g_cv);
    while (g_aberta) pthread_cond_wait(&g_cv, &g_mu);
    g_cliente = -1;
    g_aparelho[0] = 0;
    pthread_mutex_unlock(&g_mu);
    if (motivo) {
        pthread_mutex_lock(&g_envio);
        const int quebrada = g_quebrada;
        pthread_mutex_unlock(&g_envio);
        if (!quebrada) tchau_avulso(c, motivo, motivo == TCHAU_NEGADO ? g_erro : 0);
    }
    if (depois == ST_SEM_ENCODER || depois == ST_ENCODER_RETOMADO) mudar_estado(depois);
}

static void *thread_rede(void *arg) {
    (void)arg;
    char endereco[32];
    for (;;) {
        pthread_mutex_lock(&g_mu);
        const int parar = g_parar;
        pthread_mutex_unlock(&g_mu);
        if (parar) break;
        if (g_escuta < 0) {
            endereco_local(endereco, sizeof endereco, &g_broadcast);
            if (endereco[0]) g_escuta = abrir_escuta();
            if (g_escuta < 0) { /* sem endereço ainda (Wi-Fi conectando) ou a porta não abriu: tenta de novo */
                mudar_estado(ST_SEM_REDE);
                sleep(2);
                continue;
            }
            st_log("esperando o aparelho em %s:%u, anunciando na UDP %u", endereco, g_porta_tcp, g_cfg.porta);
            mudar_estado(ST_ESPERANDO);
        }
        anunciar();
        struct pollfd pf = {.fd = g_escuta, .events = POLLIN};
        const int pr = poll(&pf, 1, 250);
        if (pr == 0 || (pr < 0 && errno == EINTR)) continue;
        int c = -1;
        struct sockaddr_in a;
        socklen_t al = sizeof a;
        if (pr > 0 && !(pf.revents & (POLLERR | POLLNVAL | POLLHUP))) {
            c = accept(g_escuta, (struct sockaddr *)&a, &al);
            if (c < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ECONNABORTED))
                continue; /* o aparelho desistiu entre o poll e o accept: normal */
        }
        if (c < 0) {
            /* a escuta quebrou (repouso, queda do Wi-Fi): fecha e reabre pelo caminho de cima, sem girar */
            st_log("a escuta quebrou (poll %d, revents 0x%x, errno %d): reabrindo", pr, (unsigned)pf.revents, errno);
            close(g_escuta);
            g_escuta = -1;
            sleep(1);
            continue;
        }
        preparar_socket(c);
        char quem[24];
        inet_ntop(AF_INET, &a.sin_addr, quem, sizeof quem);
        sessao(c, quem);
        close(c);
        pthread_mutex_lock(&g_mu);
        const int fim = g_parar;
        pthread_mutex_unlock(&g_mu);
        /* negado ou retomado: o estado fica um tempo no menu; o próximo aparelho tenta de novo */
        if (!fim && g_estado != ST_SEM_ENCODER && g_estado != ST_ENCODER_RETOMADO) mudar_estado(ST_ESPERANDO);
    }
    if (g_escuta >= 0) close(g_escuta);
    g_escuta = -1;
    if (g_anuncio >= 0) close(g_anuncio);
    g_anuncio = -1;
    return NULL;
}

/* ---- encoder ---- */
static void ao_ser_retomado(void *ctx) { /* thread do árbitro: só marca; a sessão e o encoder reagem */
    (void)ctx;
    pthread_mutex_lock(&g_mu);
    g_retomado = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

/* tira o quadro da vaga (com g_mu travado); quem chamou chama liberar depois de destravar */
typedef struct {
    void (*f)(void *);
    void *ctx;
    int tinha;
} liberacao;
static liberacao tirar_quadro(void) {
    liberacao l = {0};
    if (!g_q.cheio) return l;
    g_q.cheio = 0;
    l.f = g_q.liberar;
    l.ctx = g_q.ctx;
    l.tinha = 1;
    return l;
}
static void liberar_fora(liberacao l) {
    if (l.f) l.f(l.ctx);
}

/* a cada 5 s: quadros codificados e substituídos (o jogo entregou um mais novo antes de este ser codificado) e
 * os tempos médios de cada etapa */
static uint32_t g_substituidos;
static void medir(uint64_t espera, uint64_t conv, uint64_t cod, uint64_t env) {
    static uint64_t inicio, s_esp, s_conv, s_cod, s_env, maior, maior_esp;
    static uint32_t n;
    const uint64_t agora = agora_us();
    if (!inicio) inicio = agora;
    s_esp += espera;
    if (espera > maior_esp) maior_esp = espera;
    s_conv += conv;
    s_cod += cod;
    s_env += env;
    if (conv + cod + env > maior) maior = conv + cod + env;
    n++;
    if (agora - inicio < 60000000u) return;  // um resumo por minuto no registro
    pthread_mutex_lock(&g_mu);
    const uint32_t substituidos = g_substituidos;
    g_substituidos = 0;
    pthread_mutex_unlock(&g_mu);
    st_log("%.1f quadros/s, %u substituídos; da imagem do jogo à conversão %.1f ms (pior %.1f), conversão %.2f ms, "
           "codificação %.2f ms, envio %.2f ms (pior %.2f ms)",
           n * 1e6 / (double)(agora - inicio), substituidos, s_esp / 1e3 / n, maior_esp / 1e3, s_conv / 1e3 / n,
           s_cod / 1e3 / n, s_env / 1e3 / n, maior / 1e3);
    inicio = agora;
    s_esp = s_conv = s_cod = s_env = maior = maior_esp = 0;
    n = 0;
}

static void *thread_encoder(void *arg) {
    (void)arg;
    st_encoder *enc = NULL;
    uint32_t numero = 0;
    /* teste A/B do QP (qp_alternar_s): a fase atual e o que ela mandou */
    uint64_t ab_inicio = 0, ab_bytes = 0, ab_quadros = 0, ab_cod_us = 0;
    int ab_fabrica = 0; /* a fase: 0 = os QPs do teste, 1 = os de fábrica */
    pthread_mutex_lock(&g_mu);
    for (;;) {
        if (g_pedida && !g_aberta && !g_resultado && !g_parar) {
            const int codec = g_codec_sessao, baixa_latencia = g_baixa_latencia_sessao;
            pthread_mutex_unlock(&g_mu);
            st_enc_qp(g_cfg.qp_venc, g_cfg.qp_p_venc); /* o A/B pode ter deixado os de fábrica da sessão anterior */
            const uint32_t erro = st_enc_abrir(&enc, codec == CODEC_H265, baixa_latencia, g_cfg.largura, g_cfg.altura,
                                               g_cfg.fps, ao_ser_retomado, NULL);
            pthread_mutex_lock(&g_mu);
            g_erro = erro;
            g_aberta = enc != NULL;
            g_resultado = enc ? 1 : -1;
            numero = 0;
            ab_inicio = ab_bytes = ab_quadros = ab_cod_us = 0;
            ab_fabrica = 0;
            pthread_cond_broadcast(&g_cv);
            continue;
        }
        if (g_aberta && (!g_pedida || g_retomado || g_parar)) {
            const liberacao l = tirar_quadro();
            pthread_mutex_unlock(&g_mu);
            liberar_fora(l);
            st_enc_fechar(enc);
            enc = NULL;
            pthread_mutex_lock(&g_mu);
            g_aberta = 0;
            pthread_cond_broadcast(&g_cv);
            continue;
        }
        if (g_parar && !g_pedida && !g_aberta) break;
        if (g_aberta && g_bemvindo && g_q.cheio && !g_falha_envio && !g_falha_cod) {
            const int c = g_cliente;
            /* o quadro sai da vaga antes da conversão: o jogo já pode gravar e entregar o próximo enquanto este é
             * convertido e codificado (sem isso, metade dos quadros do jogo se perdia esperando a vaga) */
            const __typeof__(g_q) q = g_q;
            g_q.cheio = 0;
            pthread_mutex_unlock(&g_mu);
            uint8_t *y, *uv;
            uint32_t passo;
            st_enc_quadro(enc, &y, &uv, &passo);
            const uint64_t t = agora_us();
            if (st_enc_dez_bits(enc))
                st_rgba_para_p010(q.px, q.w, q.h, q.passo, q.bgra, (uint16_t *)y, (uint16_t *)uv, (int)passo,
                                  g_cfg.largura, g_cfg.altura);
            else
                st_rgba_para_nv12(q.px, q.w, q.h, q.passo, q.bgra, y, uv, (int)passo, g_cfg.largura, g_cfg.altura);
            if (q.liberar) q.liberar(q.ctx); /* os pixels já foram lidos: o jogo pode reusar o buffer */
            const uint64_t t_conv = agora_us();
            const uint8_t *dados;
            uint32_t n;
            int chave;
            if (g_cfg.qp_alternar_s && (g_cfg.qp_venc || g_cfg.qp_p_venc) && st_enc_hevc(enc)) {
                if (!ab_inicio) ab_inicio = t;
                if (t - ab_inicio >= (uint64_t)g_cfg.qp_alternar_s * 1000000u && ab_quadros) {
                    const double s = (double)(t - ab_inicio) / 1e6;
                    st_log("teste A/B: fase %s por %.1f s: %llu quadros, %.0f kbit/s, %.1f KiB por quadro, codificar "
                           "%.2f ms; agora fase %s", ab_fabrica ? "fabrica" : "teste", s,
                           (unsigned long long)ab_quadros, ab_bytes * 8.0 / s / 1000.0,
                           ab_bytes / 1024.0 / (double)ab_quadros, ab_cod_us / 1000.0 / (double)ab_quadros,
                           ab_fabrica ? "teste" : "fabrica");
                    ab_fabrica = !ab_fabrica;
                    if (ab_fabrica)
                        st_enc_qp_agora(enc, 0, 0);
                    else
                        st_enc_qp_agora(enc, g_cfg.qp_venc, g_cfg.qp_p_venc);
                    ab_inicio = t;
                    ab_bytes = ab_quadros = ab_cod_us = 0;
                }
            }
            const uint64_t t_cod0 = agora_us(); /* sem a troca de fase do A/B (GetConfig/SetConfig e registros) */
            if (__atomic_exchange_n(&g_pedir_chave, 0, __ATOMIC_ACQ_REL)) st_enc_pedir_chave(enc);
            const uint32_t erro = st_enc_codificar(enc, &dados, &n, &chave);
            const uint64_t t_cod = agora_us();
            if (erro) {
                st_log("quadro %u: 0x%08x", numero, erro);
                g_erro = erro;
                pthread_mutex_lock(&g_mu);
                g_falha_cod = 1; /* a sessão termina com TCHAU 2 e ST_SEM_ENCODER */
                pthread_cond_broadcast(&g_cv);
                continue;
            }
            uint8_t v[16];
            le32(v, numero++);
            le32(v + 4, 0);
            /* o instante de quando o jogo produziu a imagem (sem ele, o de agora) */
            le64(v + 8, q.capturado && q.capturado <= t ? q.capturado : t);
            if (enviar(c, MSG_VIDEO, chave ? 1 : 0, v, sizeof v, dados, n) == 0) {
                medir(q.capturado && q.capturado <= t ? t - q.capturado : 0, t_conv - t, t_cod - t_conv, agora_us() - t_cod);
                pthread_mutex_lock(&g_mu);
                g_quadros++;
                g_bytes += n;
                ab_quadros++;
                ab_bytes += n;
                ab_cod_us += t_cod - t_cod0;
            } else {
                pthread_mutex_lock(&g_mu); /* enviar já marcou g_falha_envio */
            }
            continue;
        }
        if (g_q.cheio && (!g_aberta || g_falha_envio || g_falha_cod)) {
            const liberacao l = tirar_quadro();
            pthread_mutex_unlock(&g_mu);
            liberar_fora(l);
            pthread_mutex_lock(&g_mu);
            continue;
        }
        /* toda mudança faz broadcast; o prazo é só uma rede de segurança */
        struct timespec ate;
        clock_gettime(CLOCK_REALTIME, &ate);
        ate.tv_sec += 1;
        pthread_cond_timedwait(&g_cv, &g_mu, &ate);
    }
    const liberacao l = tirar_quadro();
    pthread_mutex_unlock(&g_mu);
    liberar_fora(l);
    return NULL;
}

/* ---- som ---- */
static void *thread_audio(void *arg) {
    (void)arg;
    static int16_t bloco[AUDIO_BLOCO * 2];
    pthread_mutex_lock(&g_mu_audio);
    for (;;) {
        if (ler_flag(&g_parar)) break;
        if (!__atomic_load_n(&g_audio_on, __ATOMIC_ACQUIRE) || g_anel_n < AUDIO_BLOCO) {
            struct timespec ate;
            clock_gettime(CLOCK_REALTIME, &ate);
            ate.tv_nsec += 50000000;
            if (ate.tv_nsec >= 1000000000) {
                ate.tv_sec++;
                ate.tv_nsec -= 1000000000;
            }
            pthread_cond_timedwait(&g_cv_audio, &g_mu_audio, &ate);
            continue;
        }
        for (uint32_t i = 0; i < AUDIO_BLOCO; i++) {
            const uint32_t k = (g_anel_ini + i) % AUDIO_ANEL;
            bloco[2 * i] = g_anel[2 * k];
            bloco[2 * i + 1] = g_anel[2 * k + 1];
        }
        g_anel_ini = (g_anel_ini + AUDIO_BLOCO) % AUDIO_ANEL;
        g_anel_n -= AUDIO_BLOCO;
        /* o instante da primeira amostra do bloco: o que ainda espera no anel veio depois dela */
        const uint64_t instante = agora_us() - (uint64_t)(g_anel_n + AUDIO_BLOCO) * 1000000u / AUDIO_TAXA;
        const int c = g_audio_cliente;
        if (ler_flag(&g_parar) || ler_flag(&g_retomado)) { /* a sessão está acabando: o bloco fica, o TCHAU vem */
            g_anel_n = 0;
            continue;
        }
        const uint32_t numero = g_audio_numero++;
        g_audio_em_envio = 1;
        pthread_mutex_unlock(&g_mu_audio);
        uint8_t cab[16];
        le32(cab, numero);
        le32(cab + 4, AUDIO_BLOCO);
        le64(cab + 8, instante);
        enviar(c, MSG_AUDIO, 0, cab, sizeof cab, bloco, sizeof bloco); /* little-endian: o PS5 também é */
        pthread_mutex_lock(&g_mu_audio);
        g_audio_em_envio = 0;
        pthread_cond_broadcast(&g_cv_audio);
    }
    pthread_mutex_unlock(&g_mu_audio);
    return NULL;
}

void st_preferir_codec(uint16_t codec) {
    __atomic_store_n(&g_codec_pref, codec == CODEC_H265 ? CODEC_H265 : CODEC_H264, __ATOMIC_RELAXED);
}

int st_quer_audio(void) { return __atomic_load_n(&g_audio_on, __ATOMIC_RELAXED); }

void st_enviar_audio(const int16_t *pcm, int amostras) {
    if (!pcm || amostras <= 0 || !__atomic_load_n(&g_audio_on, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&g_mu_audio);
    if (!g_audio_on) {
        pthread_mutex_unlock(&g_mu_audio);
        return;
    }
    for (int i = 0; i < amostras; i++) {
        if (g_anel_n == AUDIO_ANEL) { /* cheio (rede parada): o mais velho sai, o atraso não cresce */
            g_anel_ini = (g_anel_ini + 1) % AUDIO_ANEL;
            g_anel_n--;
        }
        const uint32_t k = (g_anel_ini + g_anel_n) % AUDIO_ANEL;
        g_anel[2 * k] = pcm[2 * i];
        g_anel[2 * k + 1] = pcm[2 * i + 1];
        g_anel_n++;
    }
    if (g_anel_n >= AUDIO_BLOCO) pthread_cond_signal(&g_cv_audio);
    pthread_mutex_unlock(&g_mu_audio);
}

/* ---- interface ---- */
static int eh_thread_da_biblioteca(void) {
    const pthread_t eu = pthread_self();
    return g_ligada && (pthread_equal(eu, g_t_rede) || pthread_equal(eu, g_t_enc) ||
                        (g_cfg.audio && pthread_equal(eu, g_t_audio)));
}

int st_ligar(const st_config_t *cfg) {
    pthread_mutex_lock(&g_mu);
    if (g_ligada || g_desligando) {
        const int r = g_desligando ? -1 : 0;
        pthread_mutex_unlock(&g_mu);
        return r;
    }
    g_cfg = *cfg;
    acordar_preparar();
    if (!g_cfg.porta) g_cfg.porta = PORTA_PADRAO;
    if (!g_cfg.largura || !g_cfg.altura) {
        g_cfg.largura = 960;
        g_cfg.altura = 540;
    }
    /* os tamanhos que a Venc aceita: outro custaria uma ida ao árbitro e um NEGADO a cada aparelho */
    static const uint16_t aceitos[][2] = {{640, 360}, {960, 540}, {1280, 720}, {1920, 1080}};
    int valido = 0;
    for (unsigned i = 0; i < sizeof aceitos / sizeof aceitos[0]; i++)
        valido |= g_cfg.largura == aceitos[i][0] && g_cfg.altura == aceitos[i][1];
    if (!valido) {
        pthread_mutex_unlock(&g_mu);
        st_log("tamanho %ux%u não aceito pelo encoder (640x360, 960x540, 1280x720 ou 1920x1080)", cfg->largura,
               cfg->altura);
        return EINVAL;
    }
    g_cfg.fps = g_cfg.fps && g_cfg.fps <= 30 ? 30 : 60;
    snprintf(g_jogo, sizeof g_jogo, "%s", cfg->jogo ? cfg->jogo : "");
    g_cfg.jogo = g_jogo;
    g_parar = g_pedida = g_aberta = g_resultado = g_retomado = g_falha_envio = g_falha_cod = g_bemvindo = 0;
    g_espera_ate = 0;
    g_falhas_seguidas = g_desistiu = 0;
    g_ligada_em = agora_us();
    g_erro = 0;
    g_cfg.audio = g_cfg.audio ? 1 : 0;
    g_cfg.codec = g_cfg.codec == CODEC_H265 ? CODEC_H265 : CODEC_H264;
    __atomic_store_n(&g_codec_pref, g_cfg.codec, __ATOMIC_RELAXED);
    st_enc_modo(g_cfg.modo_venc);
    st_enc_bits(g_cfg.bits_venc);
    st_enc_taxa(g_cfg.taxa_venc);
    st_enc_qp(g_cfg.qp_venc, g_cfg.qp_p_venc);
    st_enc_depurar(g_cfg.depurar_venc);
    int r = pthread_create(&g_t_enc, NULL, thread_encoder, NULL);
    if (!r && g_cfg.audio) {
        r = pthread_create(&g_t_audio, NULL, thread_audio, NULL);
        if (r) {
            g_parar = 1;
            pthread_cond_broadcast(&g_cv);
            pthread_mutex_unlock(&g_mu);
            pthread_join(g_t_enc, NULL);
            return r;
        }
    }
    if (!r) {
        r = pthread_create(&g_t_rede, NULL, thread_rede, NULL);
        if (r) {
            g_parar = 1;
            pthread_cond_broadcast(&g_cv);
            pthread_mutex_unlock(&g_mu);
            pthread_join(g_t_enc, NULL);
            if (g_cfg.audio) {
                pthread_mutex_lock(&g_mu_audio);
                pthread_cond_broadcast(&g_cv_audio);
                pthread_mutex_unlock(&g_mu_audio);
                pthread_join(g_t_audio, NULL);
            }
            return r;
        }
    }
    g_ligada = !r;
    pthread_mutex_unlock(&g_mu);
    if (!r) st_log("ligada: vídeo %ux%u a %u fps%s", g_cfg.largura, g_cfg.altura, g_cfg.fps, g_cfg.audio ? ", com som" : "");
    return r;
}

void st_desligar(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_ligada && !g_desligando) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    if (eh_thread_da_biblioteca()) { /* de dentro de um callback: o join esperaria a própria thread */
        pthread_mutex_unlock(&g_mu);
        st_log("st_desligar chamado de dentro de um callback da biblioteca: ignorado");
        return;
    }
    /* outra thread já está desligando: espera ela acabar (quem chama conta com o encoder devolvido na volta) */
    while (g_desligando) pthread_cond_wait(&g_cv, &g_mu);
    if (!g_ligada) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    g_desligando = 1;
    g_parar = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_join(g_t_rede, NULL);
    pthread_mutex_lock(&g_mu);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_join(g_t_enc, NULL);
    if (g_cfg.audio) {
        pthread_mutex_lock(&g_mu_audio);
        pthread_cond_broadcast(&g_cv_audio);
        pthread_mutex_unlock(&g_mu_audio);
        pthread_join(g_t_audio, NULL);
    }
    pthread_mutex_lock(&g_mu);
    g_ligada = 0;
    g_desligando = 0;
    pthread_cond_broadcast(&g_cv); /* quem esperava num st_desligar concorrente */
    pthread_mutex_unlock(&g_mu);
    mudar_estado(ST_DESLIGADA);
}

st_estado_t st_estado(void) { return g_estado; }

const char *st_descrever(st_estado_t e) {
    switch (e) {
    case ST_DESLIGADA: return "desligada";
    case ST_ESPERANDO: return "esperando o aparelho";
    case ST_CONECTANDO: return "conectando";
    case ST_TRANSMITINDO: return "conectada";
    case ST_SEM_REDE: return "sem rede";
    case ST_SEM_ENCODER: return "o sistema não liberou o encoder";
    case ST_ENCODER_RETOMADO: return "o sistema pegou o encoder de volta";
    }
    return "?";
}

int st_endereco(char *texto, int tamanho) {
    if (tamanho <= 0) return 0;
    texto[0] = 0;
    if (g_estado == ST_DESLIGADA || g_estado == ST_SEM_REDE) return 0;
    char ip[32];
    endereco_local(ip, sizeof ip, NULL);
    if (!ip[0]) return 0;
    return snprintf(texto, (size_t)tamanho, "%s:%u", ip, g_porta_tcp);
}

uint32_t st_erro(void) { return g_erro; }

int st_aparelho(char *texto, int tamanho) {
    if (tamanho <= 0) return 0;
    pthread_mutex_lock(&g_mu);
    const int n = snprintf(texto, (size_t)tamanho, "%s", g_aparelho);
    pthread_mutex_unlock(&g_mu);
    return n;
}

void st_contadores(uint64_t *quadros, uint64_t *bytes) {
    pthread_mutex_lock(&g_mu);
    if (quadros) *quadros = g_quadros;
    if (bytes) *bytes = g_bytes;
    pthread_mutex_unlock(&g_mu);
}

static int quer_quadro_travado(void) {
    return g_aberta && g_bemvindo && !g_retomado && !g_falha_envio && !g_falha_cod && !g_parar;
}

int st_quer_quadro(void) {
    if (g_estado != ST_TRANSMITINDO) return 0; /* leitura sem trava: só uma dica barata, st_enviar_quadro confere */
    pthread_mutex_lock(&g_mu);
    const int quer = quer_quadro_travado() && !g_q.cheio;
    pthread_mutex_unlock(&g_mu);
    return quer;
}

int st_enviar_quadro(const void *pixels, int largura, int altura, int passo, int bgra, void (*liberar)(void *),
                     void *ctx_liberar) {
    return st_enviar_quadro_em(pixels, largura, altura, passo, bgra, 0, liberar, ctx_liberar);
}

uint64_t st_agora_us(void) { return agora_us(); }

int st_enviar_quadro_em(const void *pixels, int largura, int altura, int passo, int bgra, uint64_t capturado_us,
                        void (*liberar)(void *), void *ctx_liberar) {
    pthread_mutex_lock(&g_mu);
    const int quer = quer_quadro_travado() && pixels && largura > 0 && altura > 0 && passo >= largura * 4;
    if (!quer) {
        pthread_mutex_unlock(&g_mu);
        if (liberar) liberar(ctx_liberar);
        return -1;
    }
    /* vaga cheia: o mais novo ganha (o que esperava já ficou velho) */
    const liberacao velho = tirar_quadro();
    if (velho.tinha) g_substituidos++;
    g_q.px = pixels;
    g_q.capturado = capturado_us;
    g_q.w = largura;
    g_q.h = altura;
    g_q.passo = passo;
    g_q.bgra = bgra;
    g_q.liberar = liberar;
    g_q.ctx = ctx_liberar;
    g_q.cheio = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    liberar_fora(velho);
    return 0;
}
