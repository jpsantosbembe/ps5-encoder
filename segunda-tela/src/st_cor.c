/* Segunda tela: RGBA para NV12, BT.709 em faixa limitada (a que o SPS da Venc sinaliza: o decodificador do
 * aparelho converte de volta com a mesma matriz). Os pixels de entrada já estão codificados para a tela (sRGB),
 * como o vídeo espera. Coeficientes x256:
 *   Y = 16  + ( 47 R + 157 G +  16 B) / 256
 *   U = 128 + (-26 R -  87 G + 112 B) / 256
 *   V = 128 + (112 R - 102 G -  10 B) / 256   (U e V da média de cada bloco 2x2) */
#include "st_interno.h"

static inline uint8_t luma(int r, int g, int b) { return (uint8_t)(16 + ((47 * r + 157 * g + 16 * b + 128) >> 8)); }

void st_rgba_para_nv12(const uint8_t *rgba, int w, int h, int passo_rgba, int bgra, uint8_t *y, uint8_t *uv,
                       int passo, int W, int H) {
    const int ir = bgra ? 2 : 0, ib = bgra ? 0 : 2;
    const int mesmo = w == W && h == H;
    /* vizinho mais próximo quando o tamanho difere: coluna de origem de cada coluna de destino */
    static int col[4096];
    if (!mesmo)
        for (int i = 0; i < W && i < 4096; i++) col[i] = (int)(((int64_t)i * w + w / 2) / W);
    for (int j = 0; j + 1 < H; j += 2) {
        const uint8_t *l0 = rgba + (size_t)(mesmo ? j : (int)(((int64_t)j * h + h / 2) / H)) * (size_t)passo_rgba;
        const uint8_t *l1 = rgba + (size_t)(mesmo ? j + 1 : (int)(((int64_t)(j + 1) * h + h / 2) / H)) * (size_t)passo_rgba;
        uint8_t *y0 = y + (size_t)j * (size_t)passo, *y1 = y0 + passo, *c = uv + (size_t)(j / 2) * (size_t)passo;
        for (int i = 0; i + 1 < W; i += 2) {
            const uint8_t *a = l0 + 4 * (mesmo ? i : col[i]), *b = l0 + 4 * (mesmo ? i + 1 : col[i + 1]);
            const uint8_t *d = l1 + 4 * (mesmo ? i : col[i]), *e = l1 + 4 * (mesmo ? i + 1 : col[i + 1]);
            y0[i] = luma(a[ir], a[1], a[ib]);
            y0[i + 1] = luma(b[ir], b[1], b[ib]);
            y1[i] = luma(d[ir], d[1], d[ib]);
            y1[i + 1] = luma(e[ir], e[1], e[ib]);
            const int r = a[ir] + b[ir] + d[ir] + e[ir], g = a[1] + b[1] + d[1] + e[1], bl = a[ib] + b[ib] + d[ib] + e[ib];
            c[i] = (uint8_t)(128 + ((-26 * r - 87 * g + 112 * bl + 512) >> 10));
            c[i + 1] = (uint8_t)(128 + ((112 * r - 102 * g - 10 * bl + 512) >> 10));
        }
    }
}
