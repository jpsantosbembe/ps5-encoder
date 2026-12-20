/* Segunda tela: RGBA para NV12, BT.709 em faixa limitada (a que o SPS da Venc sinaliza: o decodificador do
 * aparelho converte de volta com a mesma matriz). Os pixels de entrada já estão codificados para a tela (sRGB),
 * como o vídeo espera. Coeficientes x256:
 *   Y = 16  + ( 47 R + 157 G +  16 B) / 256
 *   U = 128 + (-26 R -  87 G + 112 B) / 256
 *   V = 128 + (112 R - 102 G -  10 B) / 256   (U e V da média de cada bloco 2x2) */
#include "st_interno.h"

static inline uint8_t luma(int r, int g, int b) { return (uint8_t)(16 + ((47 * r + 157 * g + 16 * b + 128) >> 8)); }

#if defined(__SSE4_1__) && defined(__SSSE3__)
#include <immintrin.h>
/* 8 pixels de largura por 2 linhas de uma vez (SSE4.1): a mesma conta inteira do caminho escalar, bit a bit. Os pares
 * de coeficientes vão em int16 na ordem dos canais da memória (R G B A ou B G R A); _mm_madd_epi16 soma cada par e o
 * _mm_hadd_epi32 junta os dois pares de um pixel. Devolve quantas colunas fez (múltiplo de 8). */
static int nv12_simd(const uint8_t *l0, const uint8_t *l1, int W, int bgra, uint8_t *y0, uint8_t *y1, uint8_t *c) {
    const __m128i cy = bgra ? _mm_setr_epi16(16, 157, 47, 0, 16, 157, 47, 0) : _mm_setr_epi16(47, 157, 16, 0, 47, 157, 16, 0);
    const __m128i cu = bgra ? _mm_setr_epi16(112, -87, -26, 0, 112, -87, -26, 0) : _mm_setr_epi16(-26, -87, 112, 0, -26, -87, 112, 0);
    const __m128i cv = bgra ? _mm_setr_epi16(-10, -102, 112, 0, -10, -102, 112, 0) : _mm_setr_epi16(112, -102, -10, 0, 112, -102, -10, 0);
    const __m128i zero = _mm_setzero_si128(), r128 = _mm_set1_epi32(128), r512 = _mm_set1_epi32(512);
    const __m128i y16 = _mm_set1_epi32(16), c128 = _mm_set1_epi32(128);
    int i = 0;
    for (; i + 8 <= W; i += 8) {
        const __m128i a0 = _mm_loadu_si128((const __m128i *)(l0 + 4 * i)), b0 = _mm_loadu_si128((const __m128i *)(l0 + 4 * i + 16));
        const __m128i a1 = _mm_loadu_si128((const __m128i *)(l1 + 4 * i)), b1 = _mm_loadu_si128((const __m128i *)(l1 + 4 * i + 16));
        /* cada vetor de 16 bits leva 2 pixels: lo = pixels 0 e 1 do grupo de 4, hi = 2 e 3 */
        const __m128i a0l = _mm_unpacklo_epi8(a0, zero), a0h = _mm_unpackhi_epi8(a0, zero);
        const __m128i b0l = _mm_unpacklo_epi8(b0, zero), b0h = _mm_unpackhi_epi8(b0, zero);
        const __m128i a1l = _mm_unpacklo_epi8(a1, zero), a1h = _mm_unpackhi_epi8(a1, zero);
        const __m128i b1l = _mm_unpacklo_epi8(b1, zero), b1h = _mm_unpackhi_epi8(b1, zero);
#define ST_Y4(lo, hi) \
    _mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_hadd_epi32(_mm_madd_epi16(lo, cy), _mm_madd_epi16(hi, cy)), r128), 8), y16)
        const __m128i ya0 = ST_Y4(a0l, a0h), yb0 = ST_Y4(b0l, b0h), ya1 = ST_Y4(a1l, a1h), yb1 = ST_Y4(b1l, b1h);
#undef ST_Y4
        const __m128i yy0 = _mm_packus_epi32(ya0, yb0), yy1 = _mm_packus_epi32(ya1, yb1);
        _mm_storel_epi64((__m128i *)(y0 + i), _mm_packus_epi16(yy0, yy0));
        _mm_storel_epi64((__m128i *)(y1 + i), _mm_packus_epi16(yy1, yy1));
        /* croma: soma de cada bloco 2x2 (cabe em int16: até 1020), os 4 canais de 2 blocos num vetor */
        const __m128i sal = _mm_add_epi16(a0l, a1l), sah = _mm_add_epi16(a0h, a1h);
        const __m128i sbl = _mm_add_epi16(b0l, b1l), sbh = _mm_add_epi16(b0h, b1h);
        const __m128i ba = _mm_unpacklo_epi64(_mm_add_epi16(sal, _mm_srli_si128(sal, 8)), _mm_add_epi16(sah, _mm_srli_si128(sah, 8)));
        const __m128i bb = _mm_unpacklo_epi64(_mm_add_epi16(sbl, _mm_srli_si128(sbl, 8)), _mm_add_epi16(sbh, _mm_srli_si128(sbh, 8)));
        /* [U0 U1 V0 V1] -> [U0 V0 U1 V1] */
#define ST_UV2(blocos)                                                                                                    \
    _mm_shuffle_epi32(_mm_add_epi32(_mm_srai_epi32(_mm_add_epi32(_mm_hadd_epi32(_mm_madd_epi16(blocos, cu), _mm_madd_epi16(blocos, cv)), r512), 10), c128), \
                      _MM_SHUFFLE(3, 1, 2, 0))
        const __m128i uva = ST_UV2(ba), uvb = ST_UV2(bb);
#undef ST_UV2
        const __m128i uv16 = _mm_packus_epi32(uva, uvb);
        _mm_storel_epi64((__m128i *)(c + i), _mm_packus_epi16(uv16, uv16));
    }
    return i;
}
#endif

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
        int i0 = 0;
#if defined(__SSE4_1__) && defined(__SSSE3__)
        if (mesmo) i0 = nv12_simd(l0, l1, W, bgra, y0, y1, c);
#endif
        for (int i = i0; i + 1 < W; i += 2) {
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

/* O mesmo em P010, para o H.265 em 10 bits: BT.709 em faixa limitada de 10 bits (Y 64..940, U/V 64..960), com
 * coeficientes x1024 (a conta em 10 bits não arredonda para 8 no meio: é aí que o degradê ganha). Cada amostra fica nos
 * 10 bits de cima de um u16. Coeficientes:
 *   Y = 64  + ( 748 R + 2516 G +  254 B) / 1024
 *   U = 512 + (-412 R - 1387 G + 1799 B) / 1024
 *   V = 512 + (1799 R - 1634 G -  165 B) / 1024   (U e V da média de cada bloco 2x2) */
static inline uint16_t luma10(int r, int g, int b) {
    return (uint16_t)((64 + ((748 * r + 2516 * g + 254 * b + 512) >> 10)) << 6);
}

void st_rgba_para_p010(const uint8_t *rgba, int w, int h, int passo_rgba, int bgra, uint16_t *y, uint16_t *uv,
                       int passo, int W, int H) {
    const int ir = bgra ? 2 : 0, ib = bgra ? 0 : 2;
    const int mesmo = w == W && h == H;
    const size_t p16 = (size_t)passo / 2; /* passo em amostras de 16 bits */
    static int col[4096];
    if (!mesmo)
        for (int i = 0; i < W && i < 4096; i++) col[i] = (int)(((int64_t)i * w + w / 2) / W);
    for (int j = 0; j + 1 < H; j += 2) {
        const uint8_t *l0 = rgba + (size_t)(mesmo ? j : (int)(((int64_t)j * h + h / 2) / H)) * (size_t)passo_rgba;
        const uint8_t *l1 = rgba + (size_t)(mesmo ? j + 1 : (int)(((int64_t)(j + 1) * h + h / 2) / H)) * (size_t)passo_rgba;
        uint16_t *y0 = y + (size_t)j * p16, *y1 = y0 + p16, *c = uv + (size_t)(j / 2) * p16;
        for (int i = 0; i + 1 < W; i += 2) {
            const uint8_t *a = l0 + 4 * (mesmo ? i : col[i]), *b = l0 + 4 * (mesmo ? i + 1 : col[i + 1]);
            const uint8_t *d = l1 + 4 * (mesmo ? i : col[i]), *e = l1 + 4 * (mesmo ? i + 1 : col[i + 1]);
            y0[i] = luma10(a[ir], a[1], a[ib]);
            y0[i + 1] = luma10(b[ir], b[1], b[ib]);
            y1[i] = luma10(d[ir], d[1], d[ib]);
            y1[i + 1] = luma10(e[ir], e[1], e[ib]);
            const int r = a[ir] + b[ir] + d[ir] + e[ir], g = a[1] + b[1] + d[1] + e[1], bl = a[ib] + b[ib] + d[ib] + e[ib];
            c[i] = (uint16_t)((512 + ((-412 * r - 1387 * g + 1799 * bl + 2048) >> 12)) << 6);
            c[i + 1] = (uint16_t)((512 + ((1799 * r - 1634 * g - 165 * bl + 2048) >> 12)) << 6);
        }
    }
}
