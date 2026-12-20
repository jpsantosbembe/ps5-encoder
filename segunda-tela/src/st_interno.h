/* Segunda tela: peças internas (encoder, cor, registro). */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* registro: uma linha, sem \n (segunda_tela.c manda para o callback do jogo) */
void st_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* ---- encoder: árbitro do sistema + libSceVenc (st_encoder.c) ---- */
typedef struct st_encoder st_encoder;

/* Pede o recurso MANUAL_ENCODE ao árbitro (espera a resposta) e cria o encoder H.264. Enquanto aberto, se o
 * sistema pedir o encoder de volta, retomado(ctx) é chamado (na thread do árbitro: só marcar e sair).
 * 0 = ok; senão o código de erro (Sony ou errno) e *e = NULL. */
/* hevc: 1 = H.265, 0 = H.264 */
/* baixa_latencia: o modo configurado (st_enc_modo); 0 = o 100, com quadro-chave periódico, para quem não pede chave. */
uint32_t st_enc_abrir(st_encoder **e, int hevc, int baixa_latencia, int largura, int altura, int fps,
                      void (*retomado)(void *), void *ctx);
/* O modo de uso da Venc nos próximos st_enc_abrir (0 = 100, o padrão; ver st_config_t.modo_venc). */
void st_enc_modo(uint32_t modo);
/* O quadro de entrada (NV12): Y em y, linhas de passo bytes; UV (intercalado) em uv, mesmo passo. */
void st_enc_quadro(st_encoder *e, uint8_t **y, uint8_t **uv, uint32_t *passo);
/* Codifica o quadro escrito em st_enc_quadro. Devolve 0 e o quadro codificado (Annex B, válido até a próxima
 * chamada); chave = IDR, com SPS e PPS na frente. */
uint32_t st_enc_codificar(st_encoder *e, const uint8_t **dados, uint32_t *tamanho, int *chave);
/* O próximo st_enc_codificar sai quadro-chave (o aparelho perdeu a sequência); registra o resultado. */
void st_enc_pedir_chave(st_encoder *e);
/* Para o encoder, libera a memória e devolve o recurso ao árbitro. */
void st_enc_fechar(st_encoder *e);

/* ---- cor (st_cor.c) ---- */
/* RGBA/BGRA (w x h, passo_rgba bytes por linha) para NV12 (W x H, passo bytes por linha, W e H pares), BT.709 em
 * faixa limitada (a que o SPS da Venc sinaliza). Tamanhos diferentes: vizinho mais próximo. */
void st_rgba_para_nv12(const uint8_t *rgba, int w, int h, int passo_rgba, int bgra, uint8_t *y, uint8_t *uv,
                       int passo, int W, int H);
