/* venc-teste: prova de que o encoder de vídeo de hardware do PS5 codifica quadros arbitrários.
 *
 * Usa a libSceVenc (/system/common/lib), a camada que a captura de tela (libSceAvcap2mvr) usa por
 * baixo, com as estruturas levantadas por engenharia reversa (notas/achados.md). Desenha barras de cor
 * em NV12 com um quadrado que anda, codifica N quadros e grava o bitstream em
 * /data/ps5-encoder/<codec>-<largura>x<altura>.h26x, com SPS/PPS na frente. Log em
 * /data/ps5-encoder/log.txt e no klog.
 *
 * Parâmetros opcionais em /data/ps5-encoder/config.txt: "codec largura altura quadros fps100"
 * (padrão: 1 1280 720 120 5994).
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>
#include <ps5/mdbg.h>

int sceKernelLoadStartModule(const char *path, size_t argc, const void *argv, uint32_t flags, void *opt, int *res);
int sceKernelDlsym(int handle, const char *symbol, void **address);
int32_t sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t len, size_t align, int type, int64_t *phys);
int32_t sceKernelReleaseDirectMemory(int64_t start, size_t len);
int32_t sceKernelMapDirectMemory(void **addr, size_t len, int prot, int flags, int64_t phys, size_t align);
int64_t sceKernelGetDirectMemorySize(void);
int32_t sceKernelMunmap(void *addr, size_t len);
int32_t sceKernelQueryMemoryProtection(void *addr, void **start, void **end, uint32_t *prot);
int sceKernelUsleep(unsigned int microseconds);
int physhm_open(const char *path, int flags, int mode, int memory_type);
const char *sceKernelGetFsSandboxRandomWord(void);
int sceKernelGetAppCategoryType(pid_t pid, uint32_t *category);

#define GOT_IOCTL 0xa4f38     /* entrada de ioctl na GOT da libSceVenc (13.60) */
#define GOT_CATEGORIA 0xa4f50 /* entrada de sceKernelGetAppCategoryType na GOT da libSceVenc (13.60) */
static pid_t g_doador;
static uint32_t g_cat_falsa;
static int cat_falsa(pid_t pid, uint32_t *out) {
    (void)pid;
    if (out) *out = g_cat_falsa;
    return 0;
}

#define PASTA "/data/ps5-encoder"
#define TIPO_MEMORIA 12   /* o tipo de memória direta que o driver de vídeo do port usa para a GPU */
#define PROT_CPU_GPU 0x33 /* CPU e GPU, leitura e escrita */
#define ALINHAMENTO 0x10000

/* ---- estruturas da libSceVenc (todas começam pelo próprio tamanho) ---- */
typedef struct {
    uint64_t size; /* 0x38 */
    uint32_t codec, width, height, depth; /* codec 1 = H.264, 3 = HEVC; profundidade 8 ou 10 */
    uint32_t taxa;   /* 2997 ou 5994: quadros por segundo x100 */
    uint32_t escala; /* 100 (300/500/800 = outro modo da tabela) */
    uint32_t modo;   /* 1..3; a captura usa 3 */
    uint32_t cota;   /* +0x24: id da vaga de cota do VCN (= recurso concedido pelo árbitro, ex. 120 MANUAL_ENCODE); 0 = nenhuma */
    uint64_t f28;    /* 1 */
    uint32_t f30, pad;
} venc_preset;
typedef struct { uint64_t size; void *sub[12]; } venc_config;          /* 0x68 */
typedef struct { uint64_t size; uint8_t b[0x30]; } venc_sub38;          /* config 1: espelha o preset */
typedef struct { uint64_t size; uint8_t b[0x08]; } venc_sub10;
typedef struct { uint64_t size; uint8_t b[0x18]; } venc_sub20;          /* config 3: pitch e formato */
typedef struct { uint64_t size; uint8_t b[0x20]; } venc_sub28;
typedef struct { uint64_t size; void *p1, *p2, *p3; } venc_start;       /* 0x20 */
typedef struct { uint64_t size, length; void *address; } venc_block;    /* 0x18 */
typedef struct { uint64_t size, length; void *address; uint8_t flag, pad[7]; } venc_region; /* 0x20 */
typedef struct { uint64_t size; venc_block *a; venc_region *b, *c; } venc_memory;           /* 0x20 */
typedef struct { uint64_t size; venc_region *region; uint32_t width, pitch, height, zero; } venc_frame;
typedef struct { uint64_t size, length; void *address; } venc_stream;   /* 0x18 */
typedef struct { uint64_t size; uint8_t b[0x28]; } venc_pic;              /* 0x30: tipo de quadro em +0xc */
typedef struct { uint64_t size; uint8_t b[0x08]; } venc_pic2;             /* 0x10 */
typedef struct {
    uint64_t size; /* 0x50 */
    uint8_t valido, pad[7];
    void *p10;
    venc_pic *pic;
    void *p20, *p28;
    venc_pic2 *pic2;
    void *p38, *p40, *p48;
} venc_info;
typedef struct { uint64_t size, status; venc_stream *stream; venc_info *info; void *extra; } venc_output; /* 0x28 */
typedef struct { uint64_t size; uint8_t sps[0x80]; uint64_t sps_len; uint8_t pps[0x80]; uint64_t pps_len; } venc_header;

_Static_assert(sizeof(venc_preset) == 0x38, "preset");
_Static_assert(sizeof(venc_config) == 0x68, "config");
_Static_assert(sizeof(venc_region) == 0x20, "region");
_Static_assert(sizeof(venc_frame) == 0x20, "frame");
_Static_assert(sizeof(venc_output) == 0x28, "output");
_Static_assert(sizeof(venc_info) == 0x50, "info");
_Static_assert(sizeof(venc_header) == 0x118, "header");

typedef int (*fn_query_preset)(venc_preset *, venc_config *, venc_start *);
typedef int (*fn_query_memory)(venc_config *, venc_memory *);
typedef int (*fn_query_header)(venc_config *, venc_header *);
typedef int (*fn_create)(venc_config *, venc_memory *, void **);
typedef int (*fn_handle)(void *);
typedef int (*fn_start)(void *, venc_start *);
typedef int (*fn_region)(void *, venc_region *);
typedef int (*fn_frame)(void *, venc_frame *);
typedef int (*fn_output)(void *, venc_output *);

static FILE *g_log;

static void logf_(const char *fmt, ...) {
    char linha[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(linha, sizeof linha, fmt, ap);
    va_end(ap);
    klog_printf("[venc-teste] %s\n", linha);
    if (g_log) {
        fprintf(g_log, "%s\n", linha);
        fflush(g_log);
    }
}

static void hexdump(const char *nome, const void *p, size_t n) {
    char s[3 * 64 + 1];
    const uint8_t *b = p;
    for (size_t off = 0; off < n; off += 32) {
        size_t k = 0;
        for (size_t i = off; i < n && i < off + 32; i++) k += (size_t)snprintf(s + k, sizeof s - k, "%02x ", b[i]);
        logf_("  %s+%03zx: %s", nome, off, s);
    }
}

typedef struct { void *addr; int64_t phys; size_t len; int comum; } bloco;
static int g_preferir_physhm; /* 7o campo do config.txt; padrão: memória direta (a que a GPU do jogo enxerga) */

/* plano B quando o processo não tem cota de memória direta: memória comum travada, como a captura faz */
static int alocar_comum(bloco *m) {
    void *p = mmap(NULL, m->len, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (p == MAP_FAILED) {
        logf_("mmap(%zu) falhou", m->len);
        return -1;
    }
    if (mlock(p, m->len)) logf_("mlock(%zu) falhou, seguindo sem", m->len);
    m->addr = p;
    m->comum = 1;
    memset(p, 0, m->len);
    return 0;
}

/* como a captura (libSceAvcap2mvr) faz: shm físico anônimo do tipo 12, mapeado CPU+GPU e travado */
static int alocar_physhm(bloco *m) {
    int fd = physhm_open((const char *)1 /* SHM_ANON */, O_RDWR | O_CREAT | O_EXCL, 0666, TIPO_MEMORIA);
    if (fd < 0) {
        logf_("physhm_open = %d, errno %d", fd, errno);
        return -1;
    }
    if (ftruncate(fd, (off_t)m->len)) {
        logf_("ftruncate(%zu) errno %d", m->len, errno);
        close(fd);
        return -1;
    }
    void *p = mmap(NULL, m->len, PROT_CPU_GPU, MAP_SHARED, fd, 0);
    int e = errno;
    close(fd);
    if (p == MAP_FAILED) {
        logf_("mmap physhm(%zu) errno %d", m->len, e);
        return -1;
    }
    if (mlock(p, m->len)) logf_("mlock physhm(%zu) errno %d", m->len, errno);
    m->addr = p;
    m->comum = 1;
    memset(p, 0, m->len);
    return 0;
}

static int alocar(bloco *m, size_t len) {
    m->len = (len + ALINHAMENTO - 1) & ~(size_t)(ALINHAMENTO - 1);
    m->addr = NULL;
    m->phys = -1;
    m->comum = 0;
    if (g_preferir_physhm && alocar_physhm(m) == 0) return 0;
    int r = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), m->len, ALINHAMENTO, TIPO_MEMORIA, &m->phys);
    if (r) {
        logf_("AllocateDirectMemory(%zu) = 0x%08x; usando memória comum", m->len, r);
        m->phys = -1;
        return alocar_comum(m);
    }
    r = sceKernelMapDirectMemory(&m->addr, m->len, PROT_CPU_GPU, 0, m->phys, ALINHAMENTO);
    if (r) {
        logf_("MapDirectMemory(%zu) = 0x%08x", m->len, r);
        sceKernelReleaseDirectMemory(m->phys, m->len);
        m->phys = -1;
        return r;
    }
    memset(m->addr, 0, m->len);
    return 0;
}

static void liberar(bloco *m) {
    if (m->addr && m->comum) {
        munlock(m->addr, m->len);
        munmap(m->addr, m->len);
        m->addr = NULL;
        return;
    }
    if (m->addr) sceKernelMunmap(m->addr, m->len);
    if (m->phys >= 0) sceKernelReleaseDirectMemory(m->phys, m->len);
    m->addr = NULL;
    m->phys = -1;
}

/* barras de cor (BT.709, faixa limitada) com um quadrado branco que atravessa a tela */
static void desenhar(uint8_t *y, uint8_t *uv, uint32_t w, uint32_t h, uint32_t pitch, int n) {
    static const uint8_t cor[8][3] = {{180, 128, 128}, {168, 44, 136}, {145, 147, 44}, {133, 63, 52},
                                      {63, 193, 204},  {51, 109, 212}, {28, 212, 120}, {16, 128, 128}};
    uint32_t lado = h / 4, qx = (uint32_t)(n * 8) % (w - lado), qy = h / 2 - lado / 2;
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++) {
            int dentro = i >= qx && i < qx + lado && j >= qy && j < qy + lado;
            y[j * pitch + i] = dentro ? 235 : cor[i * 8 / w][0];
        }
    for (uint32_t j = 0; j < h / 2; j++)
        for (uint32_t i = 0; i < w / 2; i++) {
            int dentro = i * 2 >= qx && i * 2 < qx + lado && j * 2 >= qy && j * 2 < qy + lado;
            uv[j * pitch + 2 * i] = dentro ? 128 : cor[i * 16 / w][1];
            uv[j * pitch + 2 * i + 1] = dentro ? 128 : cor[i * 16 / w][2];
        }
}

/* sceKernelDlsym por nome não acha as funções deste módulo (0x80020003); resolve pelo NID e confere
 * o endereço contra o deslocamento conhecido no módulo descriptografado do 13.60 */
static uintptr_t g_base;

static void *sym(int h, const char *nome, const char *nid, uintptr_t va) {
    void *p = (void *)kernel_dynlib_resolve(getpid(), (uint32_t)h, nid);
    if (p && !g_base) g_base = (uintptr_t)p - va;
    int confere = p && (uintptr_t)p == g_base + va;
    logf_("%-24s %s = %p%s", nome, nid, p, confere ? "" : "  <-- não confere com o deslocamento");
    return confere ? p : NULL;
}

/* Árbitro de recursos do sistema (Sce.Vsh.ResourceArbitrator, no ShellUI). Cliente: libSceResourceArbitrator (IPC).
 * Uso igual ao da libSceVideoRecording: SetCallback(recurso, cb, ud); ChangeState(recurso, "RUNNING", 0, pid);
 * o árbitro responde no callback (tipo 1 = resultado; dados[0] == 1 e estado "RUNNING" = concedido).
 * O número do recurso é o id da vaga de cota do VCN: SYSTEM_VIDEO_RECORDING_2K = 110, MANUAL_ENCODE = 120. */
typedef void (*arb_cb_t)(uint32_t recurso, uint32_t tipo, void *dados);
typedef int (*fn_arb_setcb)(uint32_t recurso, arb_cb_t cb, void *ud);
typedef int (*fn_arb_clearcb)(uint32_t recurso);
typedef int (*fn_arb_estado)(uint32_t recurso, const char *estado, uint64_t dica, uint32_t pid);
typedef uint8_t (*fn_arb_tem)(const void *dados, const char *estado);
static fn_arb_tem g_arb_tem;
static volatile int g_arb_eventos, g_arb_tipo, g_arb_ok = -1;
static uint8_t g_arb_dados[0xb0];

static void arb_cb(uint32_t recurso, uint32_t tipo, void *dados) {
    (void)recurso;
    if (dados) memcpy(g_arb_dados, dados, sizeof g_arb_dados);
    g_arb_tipo = (int)tipo;
    if (tipo == 1) g_arb_ok = (dados && ((uint8_t *)dados)[0] == 1 && g_arb_tem && g_arb_tem(dados, "RUNNING")) ? 1 : 0;
    g_arb_eventos++;
}

static fn_arb_setcb g_arb_setcb;
static fn_arb_clearcb g_arb_clearcb;
static fn_arb_estado g_arb_estado;
static uint32_t g_arb_recurso;
static int g_arb_pedido;

static int arb_esperar(int eventos_antes, int ms) {
    for (int i = 0; i < ms / 10 && g_arb_eventos == eventos_antes; i++) sceKernelUsleep(10000);
    return g_arb_eventos != eventos_antes;
}

/* Cota do VCN (vcn_budget) no kernel 13.60. O envio do 1º comando ao firmware passa por uma checagem de
 * cota (texto 0x806d70) que, no modo 1 e sem vaga reservada para a sessão, recusa com errno 5200
 * ([vcn:A000:1612] + SCECODECKMD@F0B2:1667). As vagas são criadas pelo sistema via /dev/uvd_bgt.
 * Para teste: modo 0 (sem checagem, previsto pelo kernel) só enquanto o encoder existir; restaura no fim.
 * Instância: softc(uvd_enc)+0xc6f60; softc = cdev->si_drv1 (+0xa8); cdev no global texto+0x3535dd8.
 * +0 = modo, +4 = reler a chave 0x78022200 a cada checagem. */
#define RVA_CDEV_UVD_ENC 0x3535dd8ul
static intptr_t g_cota;
static uint64_t g_cota_orig;
static int g_cota_trocada;

static void cota_desligar(void) {
    uint64_t cdev = kernel_getlong(KERNEL_ADDRESS_TEXT_BASE + RVA_CDEV_UVD_ENC);
    char nome[8] = {0};
    if (cdev < 0xffff800000000000ull || kernel_copyout((intptr_t)cdev + 0xe0, nome, 7) || strcmp(nome, "uvd_enc")) {
        logf_("cota: cdev do uvd_enc não confere (%#lx '%s'), não mexo", (unsigned long)cdev, nome);
        return;
    }
    uint64_t softc = kernel_getlong((intptr_t)cdev + 0xa8);
    if (softc < 0xffff800000000000ull) return;
    g_cota = (intptr_t)softc + 0xc6f60;
    g_cota_orig = kernel_getlong(g_cota);
    g_cota_trocada = kernel_setlong(g_cota, 0) == 0;
    logf_("cota: %#lx modo %u reler %u -> 0 0 (%s)", (unsigned long)g_cota, (unsigned)(g_cota_orig & 0xffffffff),
          (unsigned)(g_cota_orig >> 32), g_cota_trocada ? "ok" : "falhou");
}

static void cota_restaurar(void) {
    if (!g_cota_trocada) return;
    int r = kernel_setlong(g_cota, g_cota_orig);
    logf_("cota: restaurada para modo %u reler %u (%d)", (unsigned)(g_cota_orig & 0xffffffff), (unsigned)(g_cota_orig >> 32), r);
    g_cota_trocada = 0;
}

static void cota_mostrar(const char *quando);
/* devolve o recurso ao árbitro (STOP + ClearCallback); seguro chamar mais de uma vez */
static void arb_devolver(void) {
    if (!g_arb_pedido) return;
    g_arb_pedido = 0;
    int ev = g_arb_eventos;
    int rst = g_arb_estado(g_arb_recurso, "STOP", 0, (uint32_t)getpid());
    int resp = arb_esperar(ev, 3000);
    logf_("árbitro: ChangeState(STOP) = 0x%08x, resposta %d (tipo %d)", rst, resp, g_arb_tipo);
    logf_("árbitro: ClearCallback = 0x%08x", g_arb_clearcb(g_arb_recurso));
    cota_mostrar("depois de devolver");
}

static void cota_mostrar(const char *quando) {
    uint64_t cdev = kernel_getlong(KERNEL_ADDRESS_TEXT_BASE + RVA_CDEV_UVD_ENC);
    if (cdev < 0xffff800000000000ull) return;
    uint64_t softc = kernel_getlong((intptr_t)cdev + 0xa8);
    if (softc < 0xffff800000000000ull) return;
    static uint8_t b[0x5ad0];
    if (kernel_copyout((intptr_t)softc + 0xc6f60, b, sizeof b)) return;
    const uint32_t *w = (const uint32_t *)b;
    logf_("cota (%s): modo %u reler %u", quando, w[0], w[1]);
    for (int i = 0; i < 20; i++) {
        const uint32_t *v = (const uint32_t *)(b + 0x20 + i * 0x300);
        if (v[0] != 0xffffffffu || v[2] != 0xffffffffu)
            logf_("  vaga %2d: id0 %d id1 %d cota 0x%x flag %d | %08x %08x %08x %08x", i, (int)v[0], (int)v[1], v[2], (int)v[3],
                  v[4], v[5], v[6], v[7]);
    }
    for (int i = 0; i < 40; i++) {
        const uint32_t *e = (const uint32_t *)(b + 0x4590 + i * 0x88);
        if (e[0] || e[1])
            logf_("  proc %2d: sessão %08x%08x | %08x %08x %08x pid %d id0 %d id1 %d cota 0x%x %08x %08x", i, e[1], e[0], e[2], e[3],
                  e[4], (int)e[5], (int)e[6], (int)e[7], e[8], e[9], e[10]);
    }
}

/* /dev/uvd_enc recusa (EPERM) processos comuns, mesmo com caps totais: pega emprestada a identidade
 * (authid, caps, attrs) de um processo do sistema que o driver aceite. Só a credencial deste processo muda. */
typedef struct { pid_t pid; uint64_t authid; char nome[20]; } proc_info;

static int tenta_abrir(void) {
    int fd = open("/dev/uvd_enc", O_RDWR);
    int e = fd < 0 ? errno : 0;
    if (fd >= 0) close(fd);
    return fd >= 0 ? 0 : e;
}

/* escreve um ponteiro numa entrada de GOT de módulo do sistema: libera escrita na página, escreve e devolve a proteção */
static int escrever_got(intptr_t addr, long valor) {
    void *ini = NULL, *fim = NULL;
    uint32_t prot = 0;
    int q = sceKernelQueryMemoryProtection((void *)addr, &ini, &fim, &prot);
    intptr_t pag = addr & ~(intptr_t)0x3fff;
    int m = kernel_mprotect(getpid(), pag, 0x4000, (int)(prot | PROT_READ | PROT_WRITE));
    if (m) {
        logf_("escrever_got %p: query %d prot 0x%x, kernel_mprotect = %d", (void *)addr, q, prot, m);
        return -1;
    }
    *(volatile long *)addr = valor;
    kernel_mprotect(getpid(), pag, 0x4000, (int)prot);
    return 0;
}

/* espião das chamadas da Venc ao driver: comando, retorno, errno e o argumento */
static int (*g_ioctl_orig)(int, unsigned long, ...);
static int g_espiao_quieto; /* depois do CreateEncoder: só registra erro (o log por quadro atrasa a medição) */
static int ioctl_espiao(int fd, unsigned long cmd, void *arg) {
    int r = g_ioctl_orig(fd, cmd, arg);
    int e = errno;
    if (g_espiao_quieto && r >= 0) return r;
    logf_("ioctl fd %d cmd 0x%08lx = %d, errno %d (0x%x)", fd, cmd, r, r < 0 ? e : 0, r < 0 ? e : 0);
    size_t n = (cmd >> 16) & 0x1fff;
    if (n && arg) hexdump("arg", arg, n < 0x300 ? n : 0x300);
    if ((cmd & 0xffff) == 0x8320 && arg && *(void **)arg) {
        const uint8_t *c = *(void **)arg;
        hexdump("cmd", c, 0x20);
        const uint8_t *buf = *(const uint8_t *const *)(c + 0x10);
        uint32_t tam = *(const uint32_t *)(c + 0x18);
        if (buf && tam) hexdump("ib", buf, tam * 4 < 0x400 ? tam * 4 : 0x400);
    }
    errno = e;
    return r;
}

static int prioridade(const char *nome) {
    static const char *const pref[] = {"VideoCore", "AvCapture", "Capture", "RemotePlay", "Share", "ShellCore",
                                       "ShellUI", "Broadcast", "Vsh", "Sce"};
    for (int i = 0; i < (int)(sizeof pref / sizeof *pref); i++)
        if (strstr(nome, pref[i])) return i;
    return 100;
}

static int pegar_identidade(void) {
    pid_t eu = getpid();
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t tam = 0;
    if (sysctl(mib, 4, NULL, &tam, NULL, 0)) return -1;
    tam += 64 * sizeof(struct kinfo_proc);
    void *buf = malloc(tam);
    if (!buf || sysctl(mib, 4, buf, &tam, NULL, 0)) {
        free(buf);
        return -1;
    }
    proc_info lista[512];
    int n = 0;
    for (char *p = buf; p < (char *)buf + tam && n < 512;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        if (ki->ki_pid == eu) continue;
        lista[n].pid = ki->ki_pid;
        lista[n].authid = kernel_get_ucred_authid(ki->ki_pid);
        snprintf(lista[n].nome, sizeof lista[n].nome, "%s", ki->ki_comm);
        logf_("  proc %5d %016llx %s", lista[n].pid, (unsigned long long)lista[n].authid, lista[n].nome);
        n++;
    }
    free(buf);
    /* ordena pela prioridade do nome (inserção, lista pequena) */
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && prioridade(lista[j].nome) < prioridade(lista[j - 1].nome); j--) {
            proc_info t = lista[j];
            lista[j] = lista[j - 1];
            lista[j - 1] = t;
        }
    uint64_t authid_orig = kernel_get_ucred_authid(eu);
    uint8_t caps_orig[16], attrs_orig[32];
    kernel_get_ucred_caps(eu, caps_orig);
    kernel_get_ucred_attrs(eu, attrs_orig);
    uint64_t tentados[512];
    int nt = 0;
    for (int i = 0; i < n; i++) {
        int repetido = 0;
        for (int k = 0; k < nt; k++) repetido |= tentados[k] == lista[i].authid;
        if (repetido || !lista[i].authid) continue;
        tentados[nt++] = lista[i].authid;
        uint8_t caps[16], attrs[32];
        if (kernel_get_ucred_caps(lista[i].pid, caps) || kernel_get_ucred_attrs(lista[i].pid, attrs)) continue;
        kernel_set_ucred_authid(eu, lista[i].authid);
        kernel_set_ucred_caps(eu, caps);
        kernel_set_ucred_attrs(eu, attrs);
        int e = tenta_abrir();
        logf_("identidade de %s (%d, %016llx): open = errno %d", lista[i].nome, lista[i].pid,
              (unsigned long long)lista[i].authid, e);
        if (e == 0) {
            g_doador = lista[i].pid;
            return 0;
        }
    }
    kernel_set_ucred_authid(eu, authid_orig);
    kernel_set_ucred_caps(eu, caps_orig);
    kernel_set_ucred_attrs(eu, attrs_orig);
    return -1;
}

int main(void) {
    /* dentro de um processo de jogo, sprx do sistema só carrega pelo caminho do sandbox e com a raiz original */
    pid_t pid_eu = getpid();
    char pre[512] = "";
    int npre = 0, mod_pre = -1, rr = 0;
    const char *palavra = sceKernelGetFsSandboxRandomWord();
    if (palavra && *palavra) {
        char cam[160];
        snprintf(cam, sizeof cam, "/%s/common/lib/libSceVenc.sprx", palavra);
        mod_pre = sceKernelLoadStartModule(cam, 0, NULL, 0, NULL, &rr);
        npre += snprintf(pre + npre, sizeof pre - (size_t)npre, "sandbox %s = 0x%08x; ", cam, mod_pre);
    }
    if (mod_pre < 0) {
        mod_pre = sceKernelLoadStartModule("/system/common/lib/libSceVenc.sprx", 0, NULL, 0, NULL, &rr);
        npre += snprintf(pre + npre, sizeof pre - (size_t)npre, "raiz do jogo = 0x%08x", mod_pre);
    }
    int mod_arb = -1;
    if (palavra && *palavra) {
        char cam[160];
        snprintf(cam, sizeof cam, "/%s/common/lib/libSceResourceArbitrator.sprx", palavra);
        mod_arb = sceKernelLoadStartModule(cam, 0, NULL, 0, NULL, &rr);
    }
    if (mod_arb < 0) mod_arb = sceKernelLoadStartModule("/system/common/lib/libSceResourceArbitrator.sprx", 0, NULL, 0, NULL, &rr);
    npre += snprintf(pre + npre, sizeof pre - (size_t)npre, "; árbitro = 0x%08x", mod_arb);
    /* o sandbox esconde /data: troca a raiz e devolve no fim */
    intptr_t raiz_orig = kernel_get_proc_rootdir(pid_eu), jail_orig = kernel_get_proc_jaildir(pid_eu);
    intptr_t raiz = kernel_get_root_vnode();
    if (raiz && raiz != raiz_orig) kernel_set_proc_rootdir(pid_eu, raiz);
    int out_orig = dup(1), err_orig = dup(2);
    uint64_t authid_inicio = kernel_get_ucred_authid(pid_eu);
    uint8_t caps_inicio[16], attrs_inicio[32];
    kernel_get_ucred_caps(pid_eu, caps_inicio);
    kernel_get_ucred_attrs(pid_eu, attrs_inicio);
    intptr_t got_ioctl = 0;
    long ioctl_orig = 0;
    mkdir(PASTA, 0777);
    g_log = fopen(PASTA "/log.txt", "a");
    /* os printf de erro da própria Venc ("[SceVenc:A001:linha]") vão para este arquivo */
    int fd_out = open(PASTA "/stdout.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd_out >= 0) {
        dup2(fd_out, 1);
        dup2(fd_out, 2);
        close(fd_out);
        setvbuf(stdout, NULL, _IONBF, 0);
    }
    uint32_t codec = 1, w = 1280, h = 720, quadros = 120, fps100 = 5994, forcar = 0, physhm = 0, cota = 1, id_cota = 0, arbitro = 0;
    FILE *cf = fopen(PASTA "/config.txt", "r");
    if (cf) {
        if (fscanf(cf, "%u %u %u %u %u %u %u %u %u %u", &codec, &w, &h, &quadros, &fps100, &forcar, &physhm, &cota, &id_cota, &arbitro) < 3) logf_("config.txt incompleto");
        fclose(cf);
    }
    logf_("processo %d, raiz 0x%lx -> 0x%lx, jail 0x%lx", pid_eu, (long)raiz_orig, (long)raiz, (long)jail_orig);
    g_preferir_physhm = (int)physhm;
    logf_("cota: %s; id de cota no preset: %u (0x%x)", cota ? "desligar durante o teste" : "não mexer", id_cota, id_cota);
    logf_("==== venc-teste: codec %u, %ux%u, %u quadros, fps*100 %u", codec, w, h, quadros, fps100);

    int res = 0;
    res = 0;
    logf_("carga antes da troca de raiz: %s", pre);
    int mod = mod_pre >= 0 ? mod_pre : sceKernelLoadStartModule("/system/common/lib/libSceVenc.sprx", 0, NULL, 0, NULL, &res);
    logf_("LoadStartModule libSceVenc = 0x%08x (res %d)", mod, res);
    /* processo de jogo não carrega sprx do sistema por caminho: eleva só para carregar e devolve em seguida */
    for (int t = 0; mod < 0 && t < 2; t++) {
        static const uint8_t todas[16] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                          0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        kernel_set_ucred_caps(pid_eu, todas);
        if (t == 1) kernel_set_ucred_authid(pid_eu, 0x4800000000010003ull);
        mod = sceKernelLoadStartModule("/system/common/lib/libSceVenc.sprx", 0, NULL, 0, NULL, &res);
        logf_("LoadStartModule libSceVenc (%s) = 0x%08x", t ? "caps+authid" : "caps", mod);
        kernel_set_ucred_authid(pid_eu, authid_inicio);
        kernel_set_ucred_caps(pid_eu, caps_inicio);
    }
    if (mod < 0) goto fim_restaura;

    fn_query_preset query_preset = (fn_query_preset)sym(mod, "sceVencQueryPreset", "aNlHqxTvPTE", 0x5140);
    fn_query_header query_header = (fn_query_header)sym(mod, "sceVencQueryHeader", "2cfdqkF20ZI", 0x5690);
    fn_query_memory query_memory = (fn_query_memory)sym(mod, "sceVencQueryMemorySize", "N4NG9j8mdzo", 0x5850);
    fn_create create = (fn_create)sym(mod, "sceVencCreateEncoder", "irD6EyOPBZE", 0x5e00);
    fn_handle destroy = (fn_handle)sym(mod, "sceVencDeleteEncoder", "4eX4H3CtEfk", 0x6050);
    fn_start start = (fn_start)sym(mod, "sceVencStartEncode", "6ExR0HScaLc", 0x60e0);
    fn_handle stop = (fn_handle)sym(mod, "sceVencStopEncode", "edT5HwLDgTI", 0x61e0);
    fn_region map = (fn_region)sym(mod, "sceVencMapMemory", "eh2hLMp3zDU", 0x6270);
    fn_region unmap = (fn_region)sym(mod, "sceVencUnmapMemory", "i5yjeSwjlAY", 0x63c0);
    fn_frame set_frame = (fn_frame)sym(mod, "sceVencSetDecodedFrame", "M-mpR475+UY", 0x6510);
    /* a função de saída não tem nome conhecido */
    fn_output output = (fn_output)sym(mod, "(saída, sem nome)", "2FTI1YJYNBw", 0x65e0);
    logf_("base do módulo: %p", (void *)g_base);
    got_ioctl = (intptr_t)(g_base + GOT_IOCTL);
    ioctl_orig = *(volatile long *)got_ioctl;
    if (ioctl_orig) {
        g_ioctl_orig = (int (*)(int, unsigned long, ...))(intptr_t)ioctl_orig;
        logf_("espião de ioctl: GOT %p 0x%lx -> %p (%d)", (void *)got_ioctl, ioctl_orig, (void *)&ioctl_espiao,
              escrever_got(got_ioctl, (long)(intptr_t)&ioctl_espiao));
    }
    if (!query_preset || !query_memory || !query_header || !create || !destroy || !start || !stop || !map ||
        !unmap || !set_frame || !output) {
        logf_("faltou função; parando");
        goto fim_restaura;
    }

    /* 1. preset -> configuração e parâmetros de início, como a captura faz */
    venc_preset preset = {.size = 0x38, .codec = codec, .width = w, .height = h, .depth = 8, .taxa = fps100, .escala = 100,
                          .modo = 3, .cota = id_cota, .f28 = 1};
    venc_sub38 c1 = {.size = 0x38};
    venc_sub10 c2 = {.size = 0x10};
    venc_sub20 c3 = {.size = 0x20};
    venc_config cfg = {.size = 0x68, .sub = {&c1, &c2, &c3}};
    venc_sub28 s1 = {.size = codec == 1 ? 0x18 : codec == 3 ? 0x10 : 0x28};
    venc_sub10 s2 = {.size = 0x10}, s3 = {.size = 0x10};
    venc_start st = {.size = 0x20, .p1 = &s1, .p2 = &s2, .p3 = &s3};
    int r = query_preset(&preset, &cfg, &st);
    logf_("QueryPreset = 0x%08x", r);
    if (r < 0) goto fim_restaura;
    hexdump("config1", &c1, sizeof c1);
    hexdump("config2", &c2, sizeof c2);
    hexdump("config3", &c3, sizeof c3);
    hexdump("inicio1", &s1, sizeof s1);
    /* como a captura em SDR: pitch alinhado a 256 e o par de formato 0x7a/0x6e */
    *(uint32_t *)(c3.b + 0x00) = 0x100;
    *(uint32_t *)(c3.b + 0x04) = 0x7a;
    *(uint32_t *)(c3.b + 0x08) = 0x6e;
    size_t bs_tam = (*(uint32_t *)(c3.b + 0x0c) + 15u) & ~(size_t)15;
    logf_("tamanho do bitstream pela config: %zu", bs_tam);
    if (bs_tam == 0 || bs_tam > (32u << 20)) bs_tam = 4u << 20;

    venc_header hdr = {.size = 0x118};
    r = query_header(&cfg, &hdr);
    logf_("QueryHeader = 0x%08x, SPS %llu bytes, PPS %llu bytes", r, (unsigned long long)hdr.sps_len,
          (unsigned long long)hdr.pps_len);

    /* 2. memória */
    venc_block ma = {.size = 0x18};
    venc_region mb = {.size = 0x20}, mc = {.size = 0x20};
    venc_memory mem = {.size = 0x20, .a = &ma, .b = &mb, .c = &mc};
    r = query_memory(&cfg, &mem);
    logf_("QueryMemorySize = 0x%08x: a %llu, b %llu, c %llu bytes", r, (unsigned long long)ma.length,
          (unsigned long long)mb.length, (unsigned long long)mc.length);
    if (r < 0) goto fim_restaura;
    bloco ba = {0}, bb = {0}, bc = {0}, quadro = {0}, saida = {0};
    uint32_t pitch = (w + 0xff) & ~0xffu;
    uint32_t h_alinhada = (h + 63) & ~63u;
    if (alocar(&ba, ma.length) || alocar(&bb, mb.length) || alocar(&bc, mc.length) ||
        alocar(&quadro, (size_t)pitch * h_alinhada * 3 / 2) || alocar(&saida, bs_tam)) {
        logf_("sem memória direta suficiente");
        goto fim_memoria;
    }
    ma.address = ba.addr;
    ma.length = ba.len;
    mb.address = bb.addr;
    mb.length = bb.len;
    mc.address = bc.addr;
    mc.length = bc.len;
    logf_("memória (%s): a %p, b %p, c %p, quadro %p (%zu), saída %p", bb.comum ? (g_preferir_physhm ? "physhm" : "comum") : "direta", ba.addr,
          bb.addr, bc.addr, quadro.addr, quadro.len, saida.addr);

    /* 3. encoder: sonda o dispositivo e, se a criação falhar, tenta com credenciais mais altas */
    pid_t eu = getpid();
    uint64_t authid_orig = kernel_get_ucred_authid(eu);
    uint8_t caps_orig[16];
    kernel_get_ucred_caps(eu, caps_orig);
    logf_("authid 0x%016llx, caps %02x%02x%02x%02x%02x%02x%02x%02x...", (unsigned long long)authid_orig, caps_orig[0],
          caps_orig[1], caps_orig[2], caps_orig[3], caps_orig[4], caps_orig[5], caps_orig[6], caps_orig[7]);
    static const char *const devs[] = {"/dev/uvd_enc", "/dev/dce"};
    for (int i = 0; i < 2; i++) {
        int fd = open(devs[i], O_RDWR);
        logf_("open(%s) = %d, errno %d", devs[i], fd, fd < 0 ? errno : 0);
        if (fd >= 0) close(fd);
    }
    void *enc = NULL;
    if (tenta_abrir() != 0) {
        r = pegar_identidade();
        logf_("troca de identidade: %s", r == 0 ? "/dev/uvd_enc abriu" : "nenhuma identidade abriu o dispositivo");
        if (r != 0) goto fim_memoria;
    }
    /* a Venc trata processo de app (categoria < 0x1000000) diferente de processo do sistema */
    uint32_t cat_eu = 0, cat_doador = 0;
    int rc1 = sceKernelGetAppCategoryType(getpid(), &cat_eu);
    int rc2 = g_doador ? sceKernelGetAppCategoryType(g_doador, &cat_doador) : -1;
    logf_("categoria: nossa 0x%08x (0x%08x), doador %d 0x%08x (0x%08x)", cat_eu, rc1, g_doador, cat_doador, rc2);
    intptr_t got = (intptr_t)(g_base + GOT_CATEGORIA);
    long got_orig = *(volatile long *)got;
    int got_trocada = 0;
    if (forcar && cat_eu < 0x1000000 && cat_doador >= 0x1000000 && got_orig) {
        g_cat_falsa = cat_doador;
        int w = escrever_got(got, (long)(intptr_t)&cat_falsa);
        got_trocada = w == 0;
        logf_("GOT %p: 0x%lx -> %p (%d)", (void *)got, got_orig, (void *)&cat_falsa, w);
    }
    fn_arb_setcb arb_setcb = NULL;
    fn_arb_clearcb arb_clearcb = NULL;
    fn_arb_estado arb_estado = NULL;
    if (arbitro && mod_arb >= 0) {
        arb_setcb = (fn_arb_setcb)kernel_dynlib_resolve(pid_eu, (uint32_t)mod_arb, "kJvjeet+f9I");
        arb_clearcb = (fn_arb_clearcb)kernel_dynlib_resolve(pid_eu, (uint32_t)mod_arb, "LqmYZGB-UEQ");
        arb_estado = (fn_arb_estado)kernel_dynlib_resolve(pid_eu, (uint32_t)mod_arb, "CYjfezkWcaE");
        g_arb_setcb = arb_setcb;
        g_arb_clearcb = arb_clearcb;
        g_arb_estado = arb_estado;
        g_arb_recurso = arbitro;
        g_arb_tem = (fn_arb_tem)kernel_dynlib_resolve(pid_eu, (uint32_t)mod_arb, "cT1vA0DTMcs");
        logf_("árbitro: setcb %p clearcb %p estado %p tem %p", (void *)arb_setcb, (void *)arb_clearcb, (void *)arb_estado,
              (void *)g_arb_tem);
    }
    if (arb_setcb && arb_clearcb && arb_estado && g_arb_tem) {
        cota_mostrar("antes do pedido");
        int rcb = arb_setcb(arbitro, arb_cb, NULL);
        int ev = g_arb_eventos;
        int rst = rcb < 0 ? -1 : arb_estado(arbitro, "RUNNING", 0, (uint32_t)pid_eu);
        logf_("árbitro: SetCallback(%u) = 0x%08x, ChangeState(RUNNING, pid %d) = 0x%08x", arbitro, rcb, pid_eu, rst);
        g_arb_pedido = rcb >= 0;
        if (rst >= 0 && arb_esperar(ev, 5000)) {
            logf_("árbitro: evento tipo %d, concedido %d", g_arb_tipo, g_arb_ok);
            hexdump("dados", g_arb_dados, 0x78);
        } else {
            logf_("árbitro: sem resposta em 5 s");
        }
        cota_mostrar("depois do pedido");
    }
    if (cota) cota_desligar();
    r = create(&cfg, &mem, &enc);
    logf_("CreateEncoder = 0x%08x, encoder %p", r, enc);
    g_espiao_quieto = 1;
    if (r < 0 || !enc) {
        if (got_trocada) escrever_got(got, got_orig);
        goto fim_memoria;
    }
    r = start(enc, &st);
    logf_("StartEncode = 0x%08x", r);
    if (r < 0) goto fim_encoder;
    venc_region reg = {.size = 0x20, .length = quadro.len, .address = quadro.addr, .flag = 1};
    r = map(enc, &reg);
    logf_("MapMemory = 0x%08x", r);
    if (r < 0) goto fim_parar;

    /* 4. quadros */
    char nome[128];
    snprintf(nome, sizeof nome, PASTA "/codec%u-%ux%u.%s", codec, w, h, codec == 3 ? "h265" : "h264");
    FILE *out = fopen(nome, "wb");
    if (hdr.sps_len > 4 && hdr.sps_len <= 0x80 && hdr.pps_len > 4 && hdr.pps_len <= 0x80 && out) {
        fwrite(hdr.sps, 1, hdr.sps_len, out);
        fwrite(hdr.pps, 1, hdr.pps_len, out);
    }
    uint64_t total = 0;
    int bons = 0;
    /* latência por quadro: do SetDecodedFrame até a saída pronta (µs) */
    static uint32_t lat[2048];
    uint32_t nlat = 0;
    for (uint32_t n = 0; n < quadros; n++) {
        desenhar(quadro.addr, (uint8_t *)quadro.addr + (size_t)pitch * h, w, h, pitch, (int)n);
        venc_frame fr = {.size = 0x20, .region = &reg, .width = w, .pitch = pitch, .height = h};
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        r = set_frame(enc, &fr);
        if (r < 0) {
            logf_("quadro %u: SetDecodedFrame = 0x%08x", n, r);
            break;
        }
        int tentativas = 0;
        for (;;) {
            venc_stream bs = {.size = 0x18, .length = bs_tam, .address = saida.addr};
            venc_pic pic = {.size = 0x30};
            venc_pic2 pic2 = {.size = 0x10};
            venc_info info = {.size = 0x50, .pic = &pic, .pic2 = &pic2};
            venc_output o = {.size = 0x28, .stream = &bs, .info = &info};
            r = output(enc, &o);
            if (r == (int)0x80c70101 && ++tentativas < 2500) {
                sceKernelUsleep(200);
                continue;
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            if (r >= 0 && nlat < sizeof lat / sizeof lat[0])
                lat[nlat++] = (uint32_t)((t1.tv_sec - t0.tv_sec) * 1000000 + (t1.tv_nsec - t0.tv_nsec) / 1000);
            if (n < 5 || r < 0 || n % 30 == 0)
                logf_("quadro %u: saída = 0x%08x, status %llu, %llu bytes, info válido %u tipo %u (tentativas %d)", n,
                      r, (unsigned long long)o.status, (unsigned long long)bs.length, info.valido,
                      *(uint32_t *)(pic.b + 4), tentativas);
            if (n < 2) {
                hexdump("pic", &pic, sizeof pic);
                hexdump("pic2", &pic2, sizeof pic2);
            }
            if ((r >= 0 || r == (int)0x80c70200) && bs.length > 0 && bs.length <= saida.len && out) {
                if (n == 0) hexdump("quadro0", saida.addr, bs.length < 64 ? bs.length : 64);
                fwrite(saida.addr, 1, bs.length, out);
                total += bs.length;
                bons++;
            }
            break;
        }
        if (r < 0 && r != (int)0x80c70200) break;
    }
    if (out) fclose(out);
    if (nlat) {
        uint64_t soma = 0;
        uint32_t mx = 0;
        for (uint32_t i = 0; i < nlat; i++) {
            soma += lat[i];
            if (lat[i] > mx) mx = lat[i];
        }
        for (uint32_t i = 1; i < nlat; i++) /* ordena (inserção) para mínimo, mediana e p95 */
            for (uint32_t j = i; j > 0 && lat[j - 1] > lat[j]; j--) {
                uint32_t t = lat[j]; lat[j] = lat[j - 1]; lat[j - 1] = t;
            }
        logf_("latência por quadro (µs): mín %u, mediana %u, média %llu, p95 %u, máx %u (%u quadros)", lat[0], lat[nlat / 2],
              (unsigned long long)(soma / nlat), lat[nlat * 95 / 100], mx, nlat);
    }
    logf_("%d quadros gravados, %llu bytes em %s", bons, (unsigned long long)total, nome);
    r = unmap(enc, &reg);
    logf_("UnmapMemory = 0x%08x", r);
fim_parar:
    r = stop(enc);
    logf_("StopEncode = 0x%08x", r);
fim_encoder:
    r = destroy(enc);
    logf_("DeleteEncoder = 0x%08x", r);
    arb_devolver();
    if (got_trocada) escrever_got(got, got_orig);
fim_memoria:
    liberar(&saida);
    liberar(&quadro);
    liberar(&bc);
    liberar(&bb);
    liberar(&ba);
fim_restaura:
    arb_devolver();
    cota_restaurar();
    if (ioctl_orig) escrever_got(got_ioctl, ioctl_orig);
    kernel_set_ucred_authid(pid_eu, authid_inicio);
    kernel_set_ucred_caps(pid_eu, caps_inicio);
    kernel_set_ucred_attrs(pid_eu, attrs_inicio);
    logf_("==== fim");
    if (g_log) fclose(g_log);
    fflush(stdout);
    if (out_orig >= 0) {
        dup2(out_orig, 1);
        close(out_orig);
    }
    if (err_orig >= 0) {
        dup2(err_orig, 2);
        close(err_orig);
    }
    if (raiz && raiz != raiz_orig) kernel_set_proc_rootdir(pid_eu, raiz_orig);
    return 0;
}
