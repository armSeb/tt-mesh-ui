/*
 * llm.h - a small Llama-type language model in integers (no FPU on the ARM9).
 *
 * The model file (stories.dat, made by tools/llm/mkstories.py, or assistant.dat,
 * made by tools/llm/mkchat.py) is mapped in
 * memory and used in place: 8-bit weights with one scale per row, plus the
 * tables this code needs, so that nothing here uses a float.
 */
#ifndef LLM_H
#define LLM_H
#include <stdint.h>

#define LLM_BOS 1
#define LLM_EOS 2

int  llm_init(const void *file, uint32_t size);   /* 0 = ok; the file must stay mapped */
int  llm_ctx(void);                               /* longest text, in tokens */
int  llm_vocab(void);
const int32_t *llm_forward(int tok, int pos, int want_logits, int *exp);  /* logit = v / 2^exp */
int  llm_encode(const char *s, uint16_t *out, int max);     /* no BOS */
const char *llm_piece(int tok, int *len);
int  llm_eos(void);
const int32_t *llm_template(int *npre, int *npost);  /* TLM2: tokens around a question */
void llm_set_abort(volatile const int *flag);     /* *flag != 0: llm_forward gives up at once */
void llm_penalty(const uint16_t *last, int n, int log_q8);  /* before llm_sample: less likely again */
void llm_seed(uint32_t s);
int  llm_sample(int temp_q8, int topp_q8);        /* from the last logits */

#endif
