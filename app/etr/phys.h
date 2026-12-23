/*
 * phys.h - sliding physics of Extreme Tux Racer (physics.cpp, course.cpp, racing.cpp), single precision.
 *
 * Metres and seconds; x right, y up, the course goes down towards -z.
 */
#ifndef ETR_PHYS_H
#define ETR_PHYS_H
#include <stdint.h>

typedef struct { float x, y, z; } vec_t;
typedef struct { float x, y, z, w; } quat_t;

typedef struct {
    vec_t pos, vel, force;
    quat_t orient;                       /* Tux: x right, y ahead (he lies on his belly), z down */
    float turn, turn_anim, jump_amt, time, paddle_time, jump_start, charge_start, ode_h, finish_speed, way;
    uint8_t airborne, braking, paddling, jumping, charging, begin_jump, finished, orient_ok;
    int herring, hits;                   /* herrings caught, trees hit */
} racer_t;

extern racer_t tux;

typedef struct { float turn; int brake, paddle, charge; } control_t;

static inline vec_t v3(float x, float y, float z) { vec_t r = { x, y, z }; return r; }
static inline vec_t v_add(vec_t a, vec_t b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline vec_t v_sub(vec_t a, vec_t b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline vec_t v_mul(vec_t a, float k) { return v3(a.x * k, a.y * k, a.z * k); }
static inline float v_dot(vec_t a, vec_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline vec_t v_cross(vec_t a, vec_t b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
float v_len(vec_t a);
vec_t v_norm(vec_t a);

float phys_y(float x, float z);          /* height of the ground */
int   phys_terrain(float x, float z);    /* TR_* of the nearest vertex */
void  phys_start(void);                  /* items placed, Tux on the start line */
void  phys_step(const control_t *c, float dt);
void  phys_bones(float out[][12]);       /* the 16 bones of Tux, 3x4, relative to his position */

extern float item_y[];                   /* ground height under every item */
extern uint8_t item_taken[];
#endif
