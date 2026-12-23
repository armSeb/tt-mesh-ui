/* etr_data.h - courses and the Tux model of Extreme Tux Racer, converted by tools/etr/mketr.py */
#ifndef ETR_DATA_H
#define ETR_DATA_H
#include <stdint.h>

typedef struct { int16_t x, h, diam; uint8_t kind; int32_t d; } etr_item_t;               /* cm */
typedef struct {
    const char *name;
    int nx, ny;
    float w, l, play_w, play_l, angle, scale, startx, starty, finish_brake;
    uint8_t goal_n[3], goal_t[3];                                          /* herring and seconds: bronze, silver, gold */
    const uint8_t *elev, *terr;                                            /* heights; TR_*, 2 bits each; 0 = in the pack */
    const etr_item_t *items;
    int nitems;
} etr_course_t;
typedef struct { uint8_t parent; float m[12]; } etr_bone_t;                /* 3x4, row by row, before the joint's rotation */
typedef struct { uint8_t bone, mat, vis; float m[12]; } etr_part_t;        /* unit sphere -> bone */

enum { IT_TREE, IT_BARREN, IT_SHRUB, IT_HERRING, IT_FLAG, IT_START, IT_FINISH, IT_KINDS };
enum { TR_SNOW, TR_ROCK, TR_ICE, TR_KINDS };
enum { B_ROOT, B_NECK, B_HEAD, B_LSHLDR, B_LELBOW, B_LHAND, B_RSHLDR, B_RELBOW, B_RHAND,
       B_LHIP, B_LKNEE, B_LANKLE, B_RHIP, B_RKNEE, B_RANKLE, B_TAIL, ETR_NBONES };

#define TEX_BYTES (64 * 64 + 32 * 32 + 16 * 16)     /* three sizes of a texture or sprite */
#define SKY_W 768
#define SKY_H 160

#define ETR_NCOURSES 5
extern const etr_course_t etr_courses[ETR_NCOURSES];
extern const uint8_t etr_tex[], etr_tex_pal[], etr_spr[], etr_spr_pal[], etr_sky[], etr_sky_pal[], etr_mats[];
extern const int etr_nparts;

/* the course being played (course.c) */
extern const etr_course_t *etr_cur;
extern uint8_t *etr_surf;                           /* bits 0-4 light, 5-6 terrain */
extern int8_t *etr_nml;                             /* normals: x, z (Q7) */
#define etr_course (*etr_cur)
#define etr_elev   etr_cur->elev
#define etr_items  etr_cur->items
#define etr_nitems etr_cur->nitems
int  course_load(int i);                            /* 0, or -1: no memory or no tuxracer.dat */
void course_free(void);
extern const etr_bone_t etr_bones[];
extern const etr_part_t etr_parts[];
#endif
