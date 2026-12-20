/* injetor: roda um payload ELF dentro de um processo que já está rodando (por padrão, o do jogo),
 * usando o elfldr_exec do ps5-payload-dev/elfldr (GPL-3.0, John Törnblom).
 *
 * Alvo e ELF vêm de /data/ps5-encoder/injetor.txt: "<title id ou nome do processo> <caminho do ELF>"
 * (padrão: PPSA99306 /data/ps5-encoder/venc-teste.elf). Log no klog.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#include <stdarg.h>

#include "onion/elfldr.h"
#include "onion/log.h"
#include "onion/pt.h"

/* o pt.c do OnionHEN loga por estas duas; aqui vão para o klog */
volatile int onion_log_runtime_level = 2;
void onion_log_write(onion_log_level level, const char *fmt, ...) {
    char linha[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(linha, sizeof linha, fmt, ap);
    va_end(ap);
    klog_printf("[injetor/pt %d] %s\n", (int)level, linha);
}

typedef struct app_info {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char title_id[10];
    char unknown2[0x3c];
} app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

static int contem(const void *buf, size_t n, const char *agulha) {
    size_t k = strlen(agulha);
    for (size_t i = 0; k && i + k <= n; i++)
        if (memcmp((const char *)buf + i, agulha, k) == 0) return 1;
    return 0;
}

static pid_t achar(const char *alvo) {
    /* número = pid direto */
    char *fim = NULL;
    long num = strtol(alvo, &fim, 10);
    if (fim && *fim == 0 && num > 1) return (pid_t)num;
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t tam = 0;
    pid_t achado = -1;
    if (sysctl(mib, 4, NULL, &tam, NULL, 0)) return -1;
    tam += 64 * sizeof(struct kinfo_proc);
    void *buf = malloc(tam);
    if (!buf || sysctl(mib, 4, buf, &tam, NULL, 0)) {
        free(buf);
        return -1;
    }
    for (char *p = buf; p < (char *)buf + tam;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        app_info_t ai;
        memset(&ai, 0, sizeof ai);
        sceKernelGetAppInfo(ki->ki_pid, &ai);
        /* o offset do title id muda entre firmwares: procura em qualquer posição da struct */
        if (contem(&ai, sizeof ai, alvo) || strcmp(ki->ki_comm, alvo) == 0) {
            klog_printf("[injetor] alvo %s: pid %d (%s, titulo %.9s)\n", alvo, ki->ki_pid, ki->ki_comm, ai.title_id);
            achado = ki->ki_pid;
            break;
        }
    }
    free(buf);
    return achado;
}

int main(void) {
    char alvo[64] = "PPSA99306", caminho[256] = "/data/ps5-encoder/venc-teste.elf";
    FILE *cf = fopen("/data/ps5-encoder/injetor.txt", "r");
    if (cf) {
        if (fscanf(cf, "%63s %255s", alvo, caminho) < 1) klog_puts("[injetor] injetor.txt vazio");
        fclose(cf);
    }
    pid_t pid = achar(alvo);
    if (pid <= 0) {
        klog_printf("[injetor] processo %s não encontrado\n", alvo);
        return 1;
    }
    FILE *f = fopen(caminho, "rb");
    if (!f) {
        klog_printf("[injetor] não abriu %s\n", caminho);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *elf = malloc((size_t)n);
    if (!elf || fread(elf, 1, (size_t)n, f) != (size_t)n) {
        klog_puts("[injetor] falha lendo o ELF");
        fclose(f);
        return 1;
    }
    fclose(f);
    if (elfldr_sanity_check(elf, (size_t)n)) {
        klog_puts("[injetor] ELF inválido");
        return 1;
    }
    /* ptrace exige privilégio de depurador no próprio injetor */
    kernel_set_ucred_authid(getpid(), 0x4800000000010003ull);
    if (pt_attach(pid)) {
        klog_printf("[injetor] pt_attach(%d) falhou\n", pid);
        return 1;
    }
    int r = elfldr_exec(pid, -1, elf);
    klog_printf("[injetor] elfldr_exec(%d, %s) = %d\n", pid, caminho, r);
    free(elf);
    return r ? 1 : 0;
}
