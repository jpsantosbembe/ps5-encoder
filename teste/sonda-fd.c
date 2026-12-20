/* sonda-fd: lista quais processos estão com /dev/uvd_enc (ou outro dispositivo de vídeo) aberto.
 * Só leitura: sysctl kern.proc.filedesc de cada processo. Log no klog e em /data/ps5-encoder/sonda-fd.txt. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <unistd.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

static FILE *g_log;

static void linha(const char *s) {
    klog_printf("[sonda-fd] %s\n", s);
    if (g_log) fprintf(g_log, "%s\n", s);
}

int main(void) {
    g_log = fopen("/data/ps5-encoder/sonda-fd.txt", "w");
    /* privilégio para ler a tabela de arquivos dos outros processos */
    kernel_set_ucred_authid(getpid(), 0x4800000000010003ull);
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t tam = 0;
    if (sysctl(mib, 4, NULL, &tam, NULL, 0)) {
        linha("sysctl proc falhou");
        return 1;
    }
    tam += 64 * sizeof(struct kinfo_proc);
    char *buf = malloc(tam);
    if (!buf || sysctl(mib, 4, buf, &tam, NULL, 0)) {
        linha("sysctl proc falhou");
        return 1;
    }
    char msg[512];
    int total = 0, com_dev = 0;
    for (char *p = buf; p < buf + tam;) {
        struct kinfo_proc *ki = (struct kinfo_proc *)p;
        if (ki->ki_structsize <= 0) break;
        p += ki->ki_structsize;
        total++;
        int m[4] = {CTL_KERN, KERN_PROC, KERN_PROC_FILEDESC, ki->ki_pid};
        size_t ft = 0;
        if (sysctl(m, 4, NULL, &ft, NULL, 0) || !ft) continue;
        ft += 16 * 1024;
        char *fb = malloc(ft);
        if (!fb) continue;
        if (sysctl(m, 4, fb, &ft, NULL, 0) == 0) {
            for (char *q = fb; q < fb + ft;) {
                struct kinfo_file *kf = (struct kinfo_file *)q;
                if (kf->kf_structsize <= 0) break;
                q += kf->kf_structsize;
                if (strstr(kf->kf_path, "uvd") || strstr(kf->kf_path, "vce") || strstr(kf->kf_path, "vcn") ||
                    strstr(kf->kf_path, "/dev/dce")) {
                    snprintf(msg, sizeof msg, "pid %5d %-20s authid %016llx fd %3d %s", ki->ki_pid, ki->ki_comm,
                             (unsigned long long)kernel_get_ucred_authid(ki->ki_pid), kf->kf_fd, kf->kf_path);
                    linha(msg);
                    com_dev++;
                }
            }
        } else {
            snprintf(msg, sizeof msg, "pid %5d %s: filedesc negado", ki->ki_pid, ki->ki_comm);
            linha(msg);
        }
        free(fb);
    }
    snprintf(msg, sizeof msg, "==== fim: %d processos, %d descritores de vídeo", total, com_dev);
    linha(msg);
    if (g_log) fclose(g_log);
    return 0;
}
