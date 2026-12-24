/*
 * llmrun.c - runs a stories.dat on the PC with the same integer code as the TomTom.
 *   cc -O2 -Iapp/llm -o build/tools/llmrun tools/llm/llmrun.c app/llm/llm.c
 *   llmrun stories.dat "Once upon a time" [seed]
 *   llmrun stories.dat --logits tokens.i32 out.f32     (compare with mkstories.py --check)
 */
#include "llm.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv)
{
    FILE *f = argc > 2 ? fopen(argv[1], "rb") : 0;
    if(!f) return 1;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    void *b = aligned_alloc(32, (n + 31) & ~31L);
    if(fread(b, 1, n, f) != (size_t)n || llm_init(b, n)) { fprintf(stderr, "bad model file\n"); return 1; }
    if(argc > 4 && !strcmp(argv[2], "--logits")) {
        FILE *in = fopen(argv[3], "rb"), *out = fopen(argv[4], "wb");
        int32_t t; int e;
        for(int pos = 0; fread(&t, 4, 1, in) == 1; pos++) {
            const int32_t *l = llm_forward(t, pos, 1, &e);
            for(int i = 0; i < llm_vocab(); i++) { float v = ldexpf(l[i], -e); fwrite(&v, 4, 1, out); }
        }
        fclose(out);
        return 0;
    }
    uint16_t pr[256];
    int np = llm_encode(argv[2], pr, 256), tok = LLM_BOS, pos = 0;
    llm_seed(argc > 3 ? atoi(argv[3]) : 1);
    clock_t t0 = clock();
    for(; pos < llm_ctx(); pos++) {
        llm_forward(tok, pos, pos >= np, 0);
        tok = pos < np ? pr[pos] : llm_sample(230, 230);
        if(tok <= LLM_EOS) break;
        int l; const char *p = llm_piece(tok, &l);
        fwrite(p, 1, l, stdout);
    }
    fprintf(stderr, "\n%d tokens, %.1f per second\n", pos, pos / ((double)(clock() - t0) / CLOCKS_PER_SEC));
    return 0;
}
