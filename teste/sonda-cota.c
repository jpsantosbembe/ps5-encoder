/* sonda-cota: só leitura. Despeja a tabela de cota (vcn_budget) do dispositivo /dev/uvd_enc do kernel 13.60.
 * RVAs (texto do kernel 13.60, ver notas/achados.md):
 *   0x3535dd8  global com o struct cdev* do uvd_enc (gravado pelo make_dev)
 *   cdev+0xa8  si_drv1 = softc do VCN
 *   softc+0xc6f60  instância da cota (checada em 0x806d70: erro [vcn:A000:1612])
 * Saída: /data/ps5-encoder/cota.bin (0x6000 bytes da instância) e linhas no klog. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ps5/kernel.h>
#include <ps5/klog.h>

#define RVA_CDEV_UVD_ENC 0x3535dd8ul
#define OFF_SI_DRV1 0xa8ul
#define OFF_SI_NAME 0xe0ul
#define OFF_COTA 0xc6f60ul
#define TAM_COTA 0x6000ul

static int plausivel(uint64_t p) { return p >= 0xffff800000000000ull; }

int main(void) {
    uint64_t tb = (uint64_t)KERNEL_ADDRESS_TEXT_BASE, db = (uint64_t)KERNEL_ADDRESS_DATA_BASE;
    klog_printf("[sonda-cota] texto %#lx dados %#lx (dados-texto %#lx)\n", tb, db, db - tb);
    uint64_t cdev = kernel_getlong(tb + RVA_CDEV_UVD_ENC);
    klog_printf("[sonda-cota] cdev uvd_enc = %#lx\n", cdev);
    if (!plausivel(cdev)) return 1;
    char nome[16] = {0};
    kernel_copyout(cdev + OFF_SI_NAME, nome, sizeof nome - 1);
    uint64_t softc = kernel_getlong(cdev + OFF_SI_DRV1);
    klog_printf("[sonda-cota] si_name '%s', softc %#lx\n", nome, softc);
    if (strcmp(nome, "uvd_enc") != 0 || !plausivel(softc)) return 1;
    static uint8_t buf[TAM_COTA];
    if (kernel_copyout(softc + OFF_COTA, buf, sizeof buf)) {
        klog_printf("[sonda-cota] copyout falhou\n");
        return 1;
    }
    const uint32_t *w = (const uint32_t *)buf;
    klog_printf("[sonda-cota] modo %u, consulta %u, +8 %#x, +0xc %#x, +0x10 %#x, +0x14 %#x\n", w[0], w[1], w[2], w[3], w[4], w[5]);
    for (int i = 0; i < 20; i++) {
        const uint32_t *s = (const uint32_t *)(buf + 0x20 + i * 0x300);
        klog_printf("[sonda-cota] vaga %2d: %08x %08x %08x %08x  %08x %08x %08x %08x\n", i, s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7]);
    }
    for (int i = 0; i < 40; i++) {
        const uint32_t *e = (const uint32_t *)(buf + 0x4590 + i * 0x88);
        int vazio = 1;
        for (int k = 0; k < 4; k++) if (e[k]) vazio = 0;
        if (e[4] != 0xffffffffu || e[5] != 0xffffffffu) vazio = 0;
        if (!vazio)
            klog_printf("[sonda-cota] proc %2d: %08x %08x %08x %08x  %08x %08x %08x %08x  %08x %08x %08x %08x\n", i, e[0], e[1],
                        e[2], e[3], e[4], e[5], e[6], e[7], e[8], e[9], e[10], e[11]);
    }
    FILE *f = fopen("/data/ps5-encoder/cota.bin", "wb");
    if (f) {
        fwrite(buf, 1, sizeof buf, f);
        fwrite(&softc, 8, 1, f);
        fclose(f);
    }
    klog_printf("[sonda-cota] ==== fim\n");
    return 0;
}
