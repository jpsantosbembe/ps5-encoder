/* Sonda: dentro do processo do jogo (injetada), quais portas e endereços o bind aceita. Só leitura do kernel. */
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include <ps5/klog.h>

static void tentar(uint32_t ip, uint16_t porta, int reuse, int tipo) {
    int s = socket(AF_INET, tipo, 0);
    if (s < 0) { klog_printf("[sonda-porta] socket(%d) errno %d\n", tipo, errno); return; }
    int um = 1;
    if (reuse) setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &um, sizeof um);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(porta), .sin_addr.s_addr = ip};
    int r = bind(s, (struct sockaddr *)&a, sizeof a), e = r ? errno : 0, rl = -2, el = 0;
    if (!r && tipo == SOCK_STREAM) { rl = listen(s, 2); el = rl ? errno : 0; }
    struct sockaddr_in b; socklen_t bl = sizeof b;
    getsockname(s, (struct sockaddr *)&b, &bl);
    char t[20]; inet_ntop(AF_INET, &a.sin_addr, t, sizeof t);
    klog_printf("[sonda-porta] %s %s:%u reuse %d: bind %d errno %d, listen %d errno %d, porta dada %u\n",
                tipo == SOCK_STREAM ? "tcp" : "udp", t, porta, reuse, r, e, rl, el, ntohs(b.sin_port));
    close(s);
}

int main(void) {
    pid_t eu = getpid();
    uint8_t caps[16]; kernel_get_ucred_caps(eu, caps);
    klog_printf("[sonda-porta] pid %d authid %016lx caps %02x%02x%02x%02x%02x%02x%02x%02x\n", eu,
                kernel_get_ucred_authid(eu), caps[0], caps[1], caps[2], caps[3], caps[4], caps[5], caps[6], caps[7]);
    uint32_t lan = 0;
    struct ifaddrs *l = NULL;
    if (getifaddrs(&l) == 0) {
        for (struct ifaddrs *i = l; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET) {
                uint32_t ip = ((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr.s_addr;
                char t[20]; inet_ntop(AF_INET, &ip, t, sizeof t);
                klog_printf("[sonda-porta] interface %s %s\n", i->ifa_name, t);
                if ((ntohl(ip) >> 24) != 127 && !lan) lan = ip;
            }
        freeifaddrs(l);
    } else klog_printf("[sonda-porta] getifaddrs errno %d\n", errno);
    static const uint16_t portas[] = {0, 1023, 1024, 8080, 9300, 9303, 20000, 40000, 50000, 60000};
    for (unsigned i = 0; i < sizeof portas / sizeof portas[0]; i++) tentar(htonl(INADDR_ANY), portas[i], 1, SOCK_STREAM);
    tentar(htonl(INADDR_ANY), 9300, 0, SOCK_STREAM);
    if (lan) { tentar(lan, 9300, 1, SOCK_STREAM); tentar(lan, 0, 1, SOCK_STREAM); }
    tentar(htonl(INADDR_LOOPBACK), 9300, 1, SOCK_STREAM);
    tentar(htonl(INADDR_ANY), 9300, 1, SOCK_DGRAM);
    tentar(htonl(INADDR_ANY), 0, 1, SOCK_DGRAM);
    klog_printf("[sonda-porta] ==== fim\n");
    return 0;
}
