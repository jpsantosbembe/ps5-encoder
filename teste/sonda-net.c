/* Sonda: no processo do jogo com a credencial original (o injetor agora restaura o uid), o bind pelo
 * socket() comum e pelo sceNetSocket (o caminho dos jogos). */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>

int sceNetInit(void);
int sceNetSocket(const char *nome, int familia, int tipo, int protocolo);
int sceNetBind(int s, const struct sockaddr *a, socklen_t n);
int sceNetListen(int s, int fila);
int sceNetSetsockopt(int s, int nivel, int opcao, const void *valor, socklen_t n);
int sceNetSocketClose(int s);

static struct sockaddr_in endereco(uint16_t porta) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_len = sizeof a;
    a.sin_family = AF_INET;
    a.sin_port = htons(porta);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    return a;
}

static void comum(uint16_t porta) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int um = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &um, sizeof um);
    struct sockaddr_in a = endereco(porta);
    int r = bind(s, (struct sockaddr *)&a, sizeof a), e = r ? errno : 0;
    int l = r ? -2 : listen(s, 2), el = l ? errno : 0;
    klog_printf("[sonda-net] socket() fd %d porta %u: bind %d errno %d, listen %d errno %d\n", s, porta, r, e, l, el);
    close(s);
}

static void sce(uint16_t porta) {
    int s = sceNetSocket("segunda-tela", AF_INET, SOCK_STREAM, 0);
    if (s < 0) { klog_printf("[sonda-net] sceNetSocket 0x%08x\n", (uint32_t)s); return; }
    int um = 1;
    int o = sceNetSetsockopt(s, SOL_SOCKET, SO_REUSEADDR, &um, sizeof um);
    struct sockaddr_in a = endereco(porta);
    int r = sceNetBind(s, (struct sockaddr *)&a, sizeof a);
    int l = r ? -2 : sceNetListen(s, 2);
    struct pollfd pf = {.fd = s, .events = POLLIN};
    int p = poll(&pf, 1, 0), ep = p < 0 ? errno : 0;
    struct sockaddr_in b; socklen_t bl = sizeof b; memset(&b, 0, sizeof b);
    int g = getsockname(s, (struct sockaddr *)&b, &bl);
    klog_printf("[sonda-net] sceNetSocket fd %d porta %u: opt 0x%x bind 0x%08x listen 0x%08x | poll do libkernel %d errno %d, getsockname %d porta %u\n",
                s, porta, o, (uint32_t)r, (uint32_t)l, p, ep, g, ntohs(b.sin_port));
    sceNetSocketClose(s);
}

int main(void) {
    pid_t eu = getpid();
    klog_printf("[sonda-net] pid %d uid %d ruid %d svuid %d authid %016lx\n", eu, kernel_get_ucred_uid(eu),
                kernel_get_ucred_ruid(eu), kernel_get_ucred_svuid(eu), kernel_get_ucred_authid(eu));
    klog_printf("[sonda-net] sceNetInit 0x%08x\n", (uint32_t)sceNetInit());
    comum(9300);
    comum(0);
    sce(9300);
    sce(0);
    comum(9300);
    klog_printf("[sonda-net] ==== fim\n");
    return 0;
}
