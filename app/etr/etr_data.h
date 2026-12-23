/* etr_data.h - a course and the Tux model of Extreme Tux Racer, converted by tools/etr/mketr.py */
#ifndef ETR_DATA_H
#define ETR_DATA_H
#include <stdint.h>

typedef struct { const char *name; int nx, ny; float w, l, play_w, play_l, angle, scale, startx, starty, finish_brake; } etr_course_t;
typedef struct { int16_t x; uint16_t d; int16_t h, diam; uint8_t kind; } etr_item_t;       /* cm */
typedef struct { uint8_t parent; float m[12]; } etr_bone_t;                /* 3x4, row by row, before the joint's rotation */
typedef struct { uint8_t bone, mat, vis; float m[12]; } etr_part_t;        /* unit sphere -> bone */

enum { IT_TREE, IT_BARREN, IT_SHRUB, IT_HERRING, IT_FLAG, IT_START, IT_FINISH, IT_KINDS };
enum { TR_SNOW, TR_ROCK, TR_ICE, TR_KINDS };
enum { B_ROOT, B_NECK, B_HEAD, B_LSHLDR, B_LELBOW, B_LHAND, B_RSHLDR, B_RELBOW, B_RHAND,
       B_LHIP, B_LKNEE, B_LANKLE, B_RHIP, B_RKNEE, B_RANKLE, B_TAIL, ETR_NBONES };

#define TEX_BYTES (64 * 64 + 32 * 32 + 16 * 16)     /* three sizes of a texture or sprite */
#define SKY_W 768
#define SKY_H 160

extern const etr_course_t etr_course;
extern const uint8_t etr_elev[], etr_surf[], etr_tex[], etr_tex_pal[], etr_spr[], etr_spr_pal[], etr_sky[], etr_sky_pal[], etr_mats[];
extern const int8_t etr_nml[];
extern const int etr_nitems, etr_nparts;
extern const etr_item_t etr_items[];
extern const etr_bone_t etr_bones[];
extern const etr_part_t etr_parts[];
#endif
