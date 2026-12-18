#ifndef DEMO_H
#define DEMO_H
/* "MAILLAGE", a demoscene-style demo: scenes (scenes.c) and player (demo.c) */
int  demo_init(int w, int h);                 /* tables, textures, meshes */
void demo_free(void);
void demo_frame(int t_ms, int *bright, int *flash);   /* draw time t into the 8-bit canvas */
int  demo_run(void);                          /* full screen until the end or a touch (demo.c) */
extern int demo_en;                           /* texts in English (default: French, the original) */
#endif
