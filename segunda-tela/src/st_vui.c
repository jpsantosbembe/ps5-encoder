/* Segunda tela: a cor que o SPS do H.265 anuncia.
 *
 * Em 10 bits a Venc só aceita o par de formato do HDR, e o SPS dela (um modelo fixo) anuncia BT.2020 com a curva PQ
 * (primárias 9, transferência 16, matriz 9). A imagem da segunda tela é SDR em BT.709 (st_rgba_para_p010): com o SPS
 * como está, o aparelho liga o HDR e a imagem estoura. Aqui a descrição de cor do VUI vira BT.709 (1, 1, 1); a
 * codificação não muda, só o que o cabeçalho diz dela.
 *
 * Sem dependência do PS5: compila e testa em qualquer máquina. */
#include <stdint.h>
#include <string.h>

#include "st_interno.h"

#define RBSP_MAX 512

typedef struct {
    const uint8_t *b;
    uint32_t n, p; /* em bits */
    int erro;
} leitor;

static uint32_t u(leitor *l, int k) {
    uint32_t v = 0;
    for (int i = 0; i < k; i++) {
        if (l->p >= l->n) {
            l->erro = 1;
            return 0;
        }
        v = v << 1 | ((l->b[l->p >> 3] >> (7 - (l->p & 7))) & 1u);
        l->p++;
    }
    return v;
}

static uint32_t ue(leitor *l) {
    int zeros = 0;
    while (!l->erro && u(l, 1) == 0)
        if (++zeros > 31) {
            l->erro = 1;
            return 0;
        }
    return zeros ? (1u << zeros) - 1u + u(l, zeros) : 0;
}

static void perfil_nivel(leitor *l, int max_sub) {
    u(l, 8);                         /* espaço, camada, perfil */
    u(l, 32);                        /* compatibilidade */
    u(l, 32), u(l, 16);              /* 48 bits de restrições */
    u(l, 8);                         /* nível */
    int perfil_sub[8] = {0}, nivel_sub[8] = {0};
    for (int i = 0; i < max_sub; i++) perfil_sub[i] = (int)u(l, 1), nivel_sub[i] = (int)u(l, 1);
    if (max_sub > 0)
        for (int i = max_sub; i < 8; i++) u(l, 2);
    for (int i = 0; i < max_sub; i++) {
        if (perfil_sub[i]) u(l, 32), u(l, 32), u(l, 24); /* 88 bits */
        if (nivel_sub[i]) u(l, 8);
    }
}

/* 0 = ok; -1 = um SPS que este leitor não cobre (fica como está) */
static int ate_a_cor(leitor *l, uint32_t *pos_cor) {
    u(l, 4);
    const int max_sub = (int)u(l, 3);
    u(l, 1);
    perfil_nivel(l, max_sub);
    ue(l);
    if (ue(l) == 3) u(l, 1); /* chroma_format_idc 4:4:4: separate_colour_plane */
    ue(l), ue(l);
    if (u(l, 1)) ue(l), ue(l), ue(l), ue(l); /* janela de conformidade */
    ue(l), ue(l);                              /* profundidades */
    const uint32_t log2_poc = ue(l) + 4;
    const int ordem = (int)u(l, 1);
    for (int i = ordem ? 0 : max_sub; i <= max_sub; i++) ue(l), ue(l), ue(l);
    for (int i = 0; i < 6; i++) ue(l);
    if (u(l, 1) && u(l, 1)) return -1; /* lista de escala própria: não coberta */
    u(l, 1), u(l, 1);                   /* amp, sao */
    if (u(l, 1)) {                      /* pcm */
        u(l, 4), u(l, 4);
        ue(l), ue(l);
        u(l, 1);
    }
    const uint32_t conjuntos = ue(l);
    if (conjuntos > 64) return -1;
    /* os deltas de POC de cada conjunto (S0 negativos, S1 positivos): um conjunto predito do anterior só tem as
     * entradas que a norma deriva (7-61 e 7-62), sem as de dPoc 0, e é por elas que o próximo é lido */
    int32_t s0[64][16], s1[64][16]; /* 8 KiB de pilha */
    uint32_t nn[64], np[64];
    for (uint32_t i = 0; i < conjuntos && !l->erro; i++) {
        if (i && u(l, 1)) { /* predito do anterior (no SPS, sempre do i - 1) */
            const uint32_t r = i - 1;
            const int32_t sinal = (int32_t)u(l, 1);
            const uint32_t abs_menos1 = ue(l);
            if (abs_menos1 > 32767) return -1;
            const int32_t d = (1 - 2 * sinal) * (int32_t)(abs_menos1 + 1);
            uint8_t usa[33];
            for (uint32_t j = 0; j <= nn[r] + np[r]; j++) {
                const uint32_t usado = u(l, 1);
                usa[j] = (uint8_t)(usado ? 1 : u(l, 1));
            }
            uint32_t k = 0;
            for (int j = (int)np[r] - 1; j >= 0; j--) {
                const int32_t dpoc = s1[r][j] + d;
                if (dpoc < 0 && usa[nn[r] + (uint32_t)j]) {
                    if (k >= 16) return -1;
                    s0[i][k++] = dpoc;
                }
            }
            if (d < 0 && usa[nn[r] + np[r]]) {
                if (k >= 16) return -1;
                s0[i][k++] = d;
            }
            for (uint32_t j = 0; j < nn[r]; j++) {
                const int32_t dpoc = s0[r][j] + d;
                if (dpoc < 0 && usa[j]) {
                    if (k >= 16) return -1;
                    s0[i][k++] = dpoc;
                }
            }
            nn[i] = k;
            k = 0;
            for (int j = (int)nn[r] - 1; j >= 0; j--) {
                const int32_t dpoc = s0[r][j] + d;
                if (dpoc > 0 && usa[j]) {
                    if (k >= 16) return -1;
                    s1[i][k++] = dpoc;
                }
            }
            if (d > 0 && usa[nn[r] + np[r]]) {
                if (k >= 16) return -1;
                s1[i][k++] = d;
            }
            for (uint32_t j = 0; j < np[r]; j++) {
                const int32_t dpoc = s1[r][j] + d;
                if (dpoc > 0 && usa[nn[r] + j]) {
                    if (k >= 16) return -1;
                    s1[i][k++] = dpoc;
                }
            }
            np[i] = k;
        } else {
            const uint32_t neg = ue(l), pos = ue(l);
            if (neg > 16 || pos > 16) return -1;
            int32_t poc = 0;
            for (uint32_t j = 0; j < neg; j++) {
                const uint32_t dm1 = ue(l);
                if (dm1 > 32767) return -1;
                poc -= (int32_t)dm1 + 1;
                s0[i][j] = poc;
                u(l, 1);
            }
            poc = 0;
            for (uint32_t j = 0; j < pos; j++) {
                const uint32_t dm1 = ue(l);
                if (dm1 > 32767) return -1;
                poc += (int32_t)dm1 + 1;
                s1[i][j] = poc;
                u(l, 1);
            }
            nn[i] = neg;
            np[i] = pos;
        }
    }
    if (u(l, 1)) { /* referências longas */
        const uint32_t n = ue(l);
        if (n > 32) return -1;
        for (uint32_t i = 0; i < n; i++) u(l, (int)log2_poc), u(l, 1);
    }
    u(l, 1), u(l, 1);            /* mvp temporal, suavização forte */
    if (!u(l, 1)) return -1;     /* sem VUI: nada a trocar */
    if (u(l, 1) && u(l, 8) == 255) u(l, 32); /* proporção do pixel */
    if (u(l, 1)) u(l, 1);                    /* overscan */
    if (!u(l, 1)) return -1;                 /* sem video_signal_type */
    u(l, 3), u(l, 1);                        /* formato, faixa */
    if (!u(l, 1)) return -1;                 /* sem descrição de cor */
    *pos_cor = l->p;
    return l->erro ? -1 : 0;
}

/* os valores que a H.273 define (sem os reservados): só então a posição achada é mesmo a descrição de cor */
static int cor_valida(uint32_t primarias, uint32_t transferencia, uint32_t matriz) {
    return ((primarias >= 1 && primarias <= 12 && primarias != 3) || primarias == 22) &&
           (transferencia >= 1 && transferencia <= 18 && transferencia != 3) && (matriz <= 14 && matriz != 3);
}

static void escrever8(uint8_t *b, uint32_t pos, uint8_t v) {
    for (int i = 0; i < 8; i++, pos++) {
        const uint8_t m = (uint8_t)(0x80u >> (pos & 7));
        if (v & (0x80u >> i))
            b[pos >> 3] |= m;
        else
            b[pos >> 3] &= (uint8_t)~m;
    }
}

/* fim da NAL que começa em i: o próximo 00 00 00 ou 00 00 01 */
static uint32_t fim_nal(const uint8_t *p, uint32_t n, uint32_t i) {
    for (uint32_t k = i; k + 2 < n; k++)
        if (p[k] == 0 && p[k + 1] == 0 && p[k + 2] <= 1) return k;
    return n;
}

/* Devolve quantos SPS trocou, ou -1 se algum ficou como estava (não coberto, sem descrição de cor, valores fora da
 * H.273 ou sem espaço). *tamanho sai sempre com o tamanho atual de p, mesmo com -1. */
int st_hevc_sps_bt709(uint8_t *p, uint32_t *tamanho, uint32_t capacidade) {
    uint32_t n = *tamanho;
    int trocados = 0, falhou = 0;
    for (uint32_t i = 0; i + 3 < n; i++) {
        if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) continue;
        const uint32_t ini = i + 3; /* o cabeçalho da NAL */
        if (((p[ini] >> 1) & 0x3f) != 33) continue;
        const uint32_t fim = fim_nal(p, n, ini);
        /* o RBSP (sem os bytes de prevenção) depois dos 2 bytes de cabeçalho */
        uint8_t rbsp[RBSP_MAX];
        uint32_t m = 0;
        int zeros = 0;
        int grande = 0;
        for (uint32_t k = ini + 2; k < fim && !grande; k++) {
            if (zeros >= 2 && p[k] == 3) {
                zeros = 0;
                continue;
            }
            if (m >= RBSP_MAX) {
                grande = 1;
                break;
            }
            rbsp[m++] = p[k];
            zeros = p[k] == 0 ? zeros + 1 : 0;
        }
        leitor l = {.b = rbsp, .n = m * 8u};
        uint32_t pos = 0;
        if (grande || ate_a_cor(&l, &pos) || pos + 24 > m * 8u) {
            falhou = 1;
            continue;
        }
        leitor c = {.b = rbsp, .n = m * 8u, .p = pos};
        const uint32_t prim = u(&c, 8), transf = u(&c, 8), matriz = u(&c, 8);
        if (!cor_valida(prim, transf, matriz)) {
            falhou = 1;
            continue;
        }
        escrever8(rbsp, pos, 1);      /* primárias BT.709 */
        escrever8(rbsp, pos + 8, 1);  /* transferência BT.709 */
        escrever8(rbsp, pos + 16, 1); /* matriz BT.709 */
        /* de volta, com os bytes de prevenção */
        uint8_t nal[RBSP_MAX * 3 / 2 + 2];
        uint32_t t = 0;
        nal[t++] = p[ini];
        nal[t++] = p[ini + 1];
        zeros = 0;
        for (uint32_t k = 0; k < m; k++) {
            if (zeros >= 2 && rbsp[k] <= 3) {
                nal[t++] = 3;
                zeros = 0;
            }
            nal[t++] = rbsp[k];
            zeros = rbsp[k] == 0 ? zeros + 1 : 0;
        }
        const uint32_t antes = fim - ini;
        if (n - antes + t > capacidade) {
            falhou = 1;
            continue;
        }
        memmove(p + ini + t, p + fim, n - fim);
        memcpy(p + ini, nal, t);
        n = n - antes + t;
        i = ini + t - 1;
        trocados++;
    }
    *tamanho = n;
    return falhou ? -1 : trocados;
}
