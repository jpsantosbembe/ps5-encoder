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
/* Experimentais, também para os próximos st_enc_abrir: bits do H.265 (10 = Main10; 0/8 = 8) e alvo da taxa de bits do
 * H.265 em bit/s (0 = o padrão: 5 Mbit/s até 720p, 4,5 Mbit/s acima; o pico é o dobro). */
void st_enc_bits(uint32_t bits);
/* 1 = o quadro aberto é P010 (H.265 em 10 bits): preencher com st_rgba_para_p010 em vez de st_rgba_para_nv12. */
int st_enc_dez_bits(const st_encoder *e);
/* 1 = o encoder aberto é H.265 (os QPs e a taxa de st_enc_qp/st_enc_taxa só valem nele) */
int st_enc_hevc(const st_encoder *e);
void st_enc_taxa(uint32_t bps);
/* QPs máximos do H.265 (experimental): do quadro-chave e dos demais; 0 = o de fábrica */
void st_enc_qp(uint32_t qp_chave, uint32_t qp_demais);
/* depuração: as mensagens de erro da Venc (printf dela) no nosso registro; só o libSceVenc do 13.60 */
void st_enc_depurar(int ligar);
/* teste A/B: troca os QPs máximos no encoder aberto; chamar na thread que codifica */
void st_enc_qp_agora(st_encoder *e, uint32_t qp_chave, uint32_t qp_demais);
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
/* Troca a descrição de cor dos SPS do H.265 num trecho Annex B para BT.709 (1, 1, 1), reescrevendo os bytes de
 * prevenção; o trecho pode mudar de tamanho (até capacidade). Devolve quantos SPS trocou; -1 = SPS não coberto ou
 * sem espaço (nada mudou naquele SPS). Ver st_vui.c. */
int st_hevc_sps_bt709(uint8_t *p, uint32_t *tamanho, uint32_t capacidade);
/* O mesmo em P010 (10 bits nos bits de cima de cada amostra de 16 bits), para o H.265 em 10 bits; passo em bytes. */
void st_rgba_para_p010(const uint8_t *rgba, int w, int h, int passo_rgba, int bgra, uint16_t *y, uint16_t *uv,
                       int passo, int W, int H);
