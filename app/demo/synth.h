#ifndef DEMO_SYNTH_H
#define DEMO_SYNTH_H
#include <stdint.h>
/* the demo's soft synthesizer (mono, 16 bits): plays the whole song once */
void     synth_init(int sample_rate);
void     synth_render(int16_t *out, int n);
uint32_t synth_ms(void);        /* song time of the next sample */
int      synth_done(void);
#endif
