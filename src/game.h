#ifndef GAME_H
#define GAME_H

#include <stdint.h>
#include "lcd.h"

#define MAX_ENEMIES    12
#define MAX_PROJ_ENTS  32
#define MAX_PARTICLES  40
#define MAX_DRAW_SPR   64
#define NUM_TERRAIN_COLS (LCD_W / 2)

typedef enum {
    ENEMY_AA_GUN = 0,
    ENEMY_RADAR  = 1,
    ENEMY_CHOPPER = 2
} EnemyType;

typedef enum {
    PROJ_GATLING    = 0,
    PROJ_ROCKET     = 1,
    PROJ_AA_FLAK    = 2,
    PROJ_ENEMY_SHOT = 3
} ProjKind;

typedef enum {
    PART_EXPLOSION = 0,
    PART_SMOKE     = 1,
    PART_FLAK_PUFF = 2,
    PART_SPARK     = 3
} PartKind;

typedef enum {
    SPR_AA_GUN     = 0,
    SPR_RADAR      = 1,
    SPR_CHOPPER    = 2,
    SPR_GATLING    = 3,
    SPR_ROCKET     = 4,
    SPR_AA_FLAK    = 5,
    SPR_ENEMY_SHOT = 6,
    SPR_EXPLOSION  = 7,
    SPR_SMOKE      = 8,
    SPR_FLAK_PUFF  = 9,
    SPR_SPARK      = 10
} DrawSprKind;

/* Clean control interface: driven by AI today, ready for USB-C/GPIO input later */
typedef struct {
    float   turn;        /* -1..+1 rad/s scale */
    float   pitch;       /* -1..+1 nose pitch (neg = dive / horizon up, pos = pull up) */
    float   climb;       /* -1..+1 alt target bias */
    float   throttle;    /* 0..1 forward speed fraction */
    uint8_t fire_gun;
    uint8_t fire_rocket;
} ControlInput;

typedef struct {
    float   x, y, z;
    float   vx, vy;
    float   yaw;
    int16_t hp, max_hp;
    uint8_t type;
    uint8_t alive;
    float   fire_cd;
    uint8_t hit_flash;
    uint8_t muzzle_flash;
} Enemy;

typedef struct {
    float   x, y, z;
    float   vx, vy, vz;
    float   life;
    uint8_t kind;
    int8_t  target_idx;
    uint8_t smoke_timer;
    uint8_t alive;
} Projectile;

typedef struct {
    float   x, y, z;
    float   vz;
    uint8_t age;
    uint8_t max_age;
    uint8_t size;
    uint8_t kind;
    uint8_t alive;
} Particle;

typedef struct {
    int16_t sx, sy;
    int16_t x0, x1;
    int16_t y0, y1;
    int16_t half_w, half_h;
    uint8_t z_u8;
    uint8_t kind;
    uint8_t anim;
    uint8_t flags; /* bit0 = hit_flash, bit1 = muzzle_flash */
} ProjectedSprite;

typedef struct {
    /* Camera / Helicopter state */
    float   cam_x, cam_y, cam_h;
    float   yaw;
    float   speed;
    float   base_horizon;
    int     roll_px;
    float   turn_rate;

    /* Player combat stats */
    int16_t armor;
    int16_t gun_ammo;
    int16_t rockets;
    uint32_t score;
    uint16_t kills;
    uint8_t enemies_alive;

    /* Targeting & weapons */
    int8_t  locked_idx;
    int16_t lock_sx, lock_sy;
    uint16_t lock_dist;
    uint8_t lock_valid;
    uint8_t on_target;
    uint8_t hit_marker_frames;
    uint8_t hit_kill;
    int8_t  ai_target_idx;
    float   ai_break_timer;
    float   ai_break_dir;
    float   gun_cd;
    float   rocket_cd;
    uint8_t gun_muzzle_frames;
    uint8_t gun_side;
    uint8_t rocket_side;
    uint8_t shake_frames;
    uint8_t warn_frames;
    uint8_t sector_clear_timer;
    uint8_t sector_advance;
    uint32_t rng_state;

    /* World entities */
    Enemy      enemies[MAX_ENEMIES];
    Projectile projs[MAX_PROJ_ENTS];
    Particle   parts[MAX_PARTICLES];

    /* Per-frame projected sprite draw list */
    ProjectedSprite draw_spr[MAX_DRAW_SPR];
    uint8_t         num_draw_spr;
    uint64_t        col_mask[NUM_TERRAIN_COLS];
} GameState;

static inline float torus_delta(float to, float from) {
    float d = to - from;
    if (d >  128.0f) d -= 256.0f;
    if (d < -128.0f) d += 256.0f;
    return d;
}

static inline float torus_wrap(float v) {
    while (v >= 256.0f) v -= 256.0f;
    while (v < 0.0f)    v += 256.0f;
    return v;
}

void game_init_boot(GameState *gs, uint32_t seed);
void game_init_sector(GameState *gs, const uint8_t *hmap, uint32_t seed);
void game_compute_ai_input(GameState *gs, const uint8_t *hmap, ControlInput *out, float dt, uint32_t frame);
void game_update(GameState *gs, const uint8_t *hmap, const ControlInput *in, float dt, uint32_t frame);
void game_prepare_render(GameState *gs,
                         float fwd_x, float fwd_y,
                         float right_x, float right_y,
                         int roll_fp,
                         uint32_t frame);
void game_draw_sprites_col(const GameState *gs,
                           uint16_t col_idx,
                           int x_screen,
                           uint16_t *col_buf,
                           const uint8_t *col_z);
void game_draw_canopy_col(const GameState *gs,
                          int x_screen,
                          uint16_t *col_buf);

#endif /* GAME_H */
