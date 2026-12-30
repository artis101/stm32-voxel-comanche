#include "game.h"
#include "fmath.h"
#include "sprites.h"
#include "terrain_gen.h"

#define FOV_SCALE   0.72f
#define PROJ_SCALE  58.0f
#define CROSSHAIR_Y 96

static inline uint32_t rng_next(GameState *gs) {
    uint32_t x = gs->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    gs->rng_state = x;
    return x;
}

static inline float rng_f(GameState *gs) {
    return (float)(rng_next(gs) & 0xFFFFU) * (1.0f / 65536.0f);
}

static inline uint8_t sample_h(const uint8_t *hmap, float x, float y) {
    int ix = ((int)x) & 255;
    int iy = ((int)y) & 255;
    return hmap[(iy << 8) | ix];
}

/* 3D terrain line-of-sight raymarch: returns 1 only if straight ray clears terrain */
static int has_los(const uint8_t *hmap,
                   float x0, float y0, float z0,
                   float x1, float y1, float z1) {
    float dx = torus_delta(x1, x0);
    float dy = torus_delta(y1, y0);
    float dz = z1 - z0;
    float dist = f_sqrt(dx * dx + dy * dy);
    if (dist < 3.0f) return 1;
    int n = (int)(dist * 0.45f);
    if (n < 2)  n = 2;
    if (n > 56) n = 56;
    float inv_n = 1.0f / (float)n;
    for (int s = 1; s < n; s++) {
        float frac = (float)s * inv_n;
        uint8_t h = sample_h(hmap, x0 + dx * frac, y0 + dy * frac);
        if (z0 + dz * frac < (float)h + 1.8f) return 0;
    }
    return 1;
}

static void spawn_particle(GameState *gs, float x, float y, float z,
                           float vz, uint8_t max_age, uint8_t size, uint8_t kind) {
    int slot = -1;
    uint8_t oldest = 0;
    int old_slot = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (!gs->parts[i].alive) { slot = i; break; }
        if (gs->parts[i].age >= oldest) { oldest = gs->parts[i].age; old_slot = i; }
    }
    if (slot < 0) slot = old_slot;
    Particle *p = &gs->parts[slot];
    p->x = torus_wrap(x);
    p->y = torus_wrap(y);
    p->z = z;
    p->vz = vz;
    p->age = 0;
    p->max_age = max_age;
    p->size = size;
    p->kind = kind;
    p->alive = 1;
}

static void spawn_explosion(GameState *gs, float x, float y, float z, int big) {
    spawn_particle(gs, x, y, z + 2.0f, 1.5f, big ? 15 : 10, big ? 14 : 9, PART_EXPLOSION);
    if (big) {
        for (int k = 0; k < 4; k++) {
            float ox = (rng_f(gs) - 0.5f) * 6.0f;
            float oy = (rng_f(gs) - 0.5f) * 6.0f;
            float oz = rng_f(gs) * 4.5f;
            spawn_particle(gs, x + ox, y + oy, z + oz, 4.0f + rng_f(gs) * 4.0f,
                           (uint8_t)(16 + (rng_next(gs) & 11U)), 6, PART_SMOKE);
        }
        for (int k = 0; k < 3; k++) {
            float ox = (rng_f(gs) - 0.5f) * 4.5f;
            float oy = (rng_f(gs) - 0.5f) * 4.5f;
            spawn_particle(gs, x + ox, y + oy, z + 2.0f + rng_f(gs) * 2.5f,
                           2.5f, 9, 6, PART_EXPLOSION);
        }
    } else {
        spawn_particle(gs, x, y, z + 3.0f, 3.0f, 12, 5, PART_SMOKE);
    }
}

static void spawn_proj(GameState *gs, float x, float y, float z,
                       float vx, float vy, float vz,
                       float life, uint8_t kind, int8_t target_idx) {
    int slot = -1;
    for (int i = 0; i < MAX_PROJ_ENTS; i++) {
        if (!gs->projs[i].alive) { slot = i; break; }
    }
    if (slot < 0) {
        /* Recycle oldest non-rocket projectile if possible */
        for (int i = 0; i < MAX_PROJ_ENTS; i++) {
            if (gs->projs[i].kind != PROJ_ROCKET) { slot = i; break; }
        }
        if (slot < 0) slot = 0;
    }
    Projectile *p = &gs->projs[slot];
    p->x = torus_wrap(x);
    p->y = torus_wrap(y);
    p->z = z;
    p->vx = vx;
    p->vy = vy;
    p->vz = vz;
    p->life = life;
    p->kind = kind;
    p->target_idx = target_idx;
    p->smoke_timer = 0;
    p->alive = 1;
}

static int find_enemy_spot(GameState *gs, const uint8_t *hmap, uint8_t min_h,
                           float min_player_d, float min_enemy_d, int existing,
                           float *ox, float *oy, float *oh) {
    for (int tries = 0; tries < 240; tries++) {
        float x = rng_f(gs) * 256.0f;
        float y = rng_f(gs) * 256.0f;
        uint8_t h = sample_h(hmap, x, y);
        if (h < min_h) continue;

        float pdx = torus_delta(x, gs->cam_x);
        float pdy = torus_delta(y, gs->cam_y);
        if (pdx * pdx + pdy * pdy < min_player_d * min_player_d) continue;

        int ok = 1;
        for (int j = 0; j < existing; j++) {
            float edx = torus_delta(x, gs->enemies[j].x);
            float edy = torus_delta(y, gs->enemies[j].y);
            if (edx * edx + edy * edy < min_enemy_d * min_enemy_d) { ok = 0; break; }
        }
        if (ok) {
            *ox = x;
            *oy = y;
            *oh = (float)h;
            return 1;
        }
    }
    /* Fallback: relax height requirement */
    for (int tries = 0; tries < 120; tries++) {
        float x = rng_f(gs) * 256.0f;
        float y = rng_f(gs) * 256.0f;
        uint8_t h = sample_h(hmap, x, y);
        if (h <= TERRAIN_WATER_LEVEL + 2) continue;
        *ox = x;
        *oy = y;
        *oh = (float)h;
        return 1;
    }
    *ox = 190.0f; *oy = 128.0f; *oh = (float)sample_h(hmap, 190.0f, 128.0f);
    return 0;
}

void game_init_boot(GameState *gs, uint32_t seed) {
    uint8_t *p = (uint8_t *)gs;
    for (uint32_t i = 0; i < sizeof(GameState); i++) p[i] = 0;
    gs->rng_state = seed ? seed : 0xC0A4C4E1U;
    gs->armor = 100;
    gs->gun_ammo = 999;
    gs->rockets = 16;
    gs->locked_idx = -1;
}

void game_init_sector(GameState *gs, const uint8_t *hmap, uint32_t seed) {
    gs->rng_state ^= seed ^ 0x9E3779B9U;
    if (gs->rng_state == 0U) gs->rng_state = 0x51A7BEEFU;

    gs->cam_x = 128.0f;
    gs->cam_y = 64.0f;
    gs->cam_h = 128.0f;
    gs->yaw = 0.8f;
    gs->speed = 24.0f;
    gs->base_horizon = 94.0f;
    gs->roll_px = 0;
    gs->turn_rate = 0.0f;

    if (gs->armor < 80) gs->armor = 85;
    gs->rockets = 16;
    gs->gun_ammo = 999;
    gs->locked_idx = -1;
    gs->lock_valid = 0;
    gs->on_target = 0;
    gs->hit_marker_frames = 0;
    gs->hit_kill = 0;
    gs->ai_target_idx = -1;
    gs->ai_break_timer = 0.0f;
    gs->ai_break_dir = 0.75f;
    gs->gun_cd = 0.0f;
    gs->rocket_cd = 0.8f;
    gs->gun_muzzle_frames = 0;
    gs->shake_frames = 0;
    gs->warn_frames = 0;
    gs->sector_clear_timer = 0;
    gs->sector_advance = 0;

    for (int i = 0; i < MAX_PROJ_ENTS; i++) gs->projs[i].alive = 0;
    for (int i = 0; i < MAX_PARTICLES; i++) gs->parts[i].alive = 0;

    /* Spawn 6 AA Guns on ridges, 3 Radar Bunkers, 3 Enemy Patrol Choppers */
    int spawned = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &gs->enemies[i];
        e->alive = 1;
        e->hit_flash = 0;
        e->muzzle_flash = 0;
        e->vx = 0.0f;
        e->vy = 0.0f;
        e->yaw = rng_f(gs) * TWO_PI_F;

        float ex, ey, eh;
        if (i < 6) {
            e->type = ENEMY_AA_GUN;
            e->hp = e->max_hp = 55;
            e->fire_cd = 1.0f + rng_f(gs) * 2.0f;
            find_enemy_spot(gs, hmap, 68, 34.0f, 26.0f, spawned, &ex, &ey, &eh);
            e->x = ex; e->y = ey; e->z = eh;
        } else if (i < 9) {
            e->type = ENEMY_RADAR;
            e->hp = e->max_hp = 70;
            e->fire_cd = 2.5f + rng_f(gs) * 2.0f;
            find_enemy_spot(gs, hmap, 48, 38.0f, 28.0f, spawned, &ex, &ey, &eh);
            e->x = ex; e->y = ey; e->z = eh;
        } else {
            e->type = ENEMY_CHOPPER;
            e->hp = e->max_hp = 60;
            e->fire_cd = 1.6f + rng_f(gs) * 1.8f;
            find_enemy_spot(gs, hmap, 32, 42.0f, 34.0f, spawned, &ex, &ey, &eh);
            e->x = ex; e->y = ey; e->z = eh + 42.0f + rng_f(gs) * 14.0f;
        }
        spawned++;
    }
    /* Ensure at least one AA gun starts reasonably ahead in the player's first corridor
     * so action kicks in immediately after sector load! */
    float fx = f_cos(gs->yaw), fy = f_sin(gs->yaw);
    float rx = -fy, ry = fx;
    float ax = torus_wrap(gs->cam_x + fx * 68.0f + rx * 6.0f);
    float ay = torus_wrap(gs->cam_y + fy * 68.0f + ry * 6.0f);
    uint8_t ah = sample_h(hmap, ax, ay);
    if (ah > TERRAIN_WATER_LEVEL + 4) {
        gs->enemies[0].x = ax;
        gs->enemies[0].y = ay;
        gs->enemies[0].z = (float)ah;
        gs->enemies[0].fire_cd = 0.8f;
    }
    /* And place one patrol chopper clearly ahead & slightly left */
    float cx = torus_wrap(gs->cam_x + fx * 82.0f - rx * 14.0f);
    float cy = torus_wrap(gs->cam_y + fy * 82.0f - ry * 14.0f);
    uint8_t ch = sample_h(hmap, cx, cy);
    gs->enemies[9].x = cx;
    gs->enemies[9].y = cy;
    gs->enemies[9].z = (float)ch + 36.0f;
    gs->enemies[9].fire_cd = 1.1f;

    gs->enemies_alive = MAX_ENEMIES;
}

void game_compute_ai_input(GameState *gs, const uint8_t *hmap, ControlInput *out, float dt, uint32_t frame) {
    float t = (float)frame * 0.03f;
    out->turn = 0.28f * f_sin(t * 0.32f);
    out->pitch = 0.0f;
    out->climb = 0.65f * f_sin(t * 0.35f);
    out->throttle = 0.82f;
    out->fire_gun = 0;
    out->fire_rocket = 0;

    if (gs->ai_break_timer > 0.0f) {
        gs->ai_break_timer -= dt;
        out->turn = gs->ai_break_dir;
        out->pitch = 0.18f;
        out->climb = 0.45f;
        out->throttle = 0.95f;
        return;
    }

    /* Sticky target selection with hysteresis so AI never snaps right-then-left */
    int best = -1;
    float best_score = 1e9f;
    float best_ang = 0.0f;
    float best_dist = 999.0f;
    int best_los = 0;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        const Enemy *e = &gs->enemies[i];
        if (!e->alive) continue;
        float dx = torus_delta(e->x, gs->cam_x);
        float dy = torus_delta(e->y, gs->cam_y);
        float d = f_sqrt(dx * dx + dy * dy);
        float ang = wrap_pi(f_atan2(dy, dx) - gs->yaw);
        int los = has_los(hmap, gs->cam_x, gs->cam_y, gs->cam_h, e->x, e->y, e->z + 5.0f);
        float s = d + f_abs(ang) * 28.0f - (los ? 120.0f : 0.0f) - (i == (int)gs->ai_target_idx ? 55.0f : 0.0f);
        if (s < best_score) {
            best_score = s;
            best = i;
            best_ang = ang;
            best_dist = d;
            best_los = los;
        }
    }
    gs->ai_target_idx = (int8_t)best;

    if (best < 0) return;

    const Enemy *tgt = &gs->enemies[best];
    float tgt_z = tgt->z + 4.0f;

    /* Latch a smooth banked climb-out breakaway BEFORE target drops behind cockpit */
    if (best_dist < 36.0f) {
        gs->ai_break_timer = 1.35f;
        gs->ai_break_dir = (best_ang >= 0.0f) ? -0.75f : 0.75f;
        out->turn = gs->ai_break_dir;
        out->pitch = 0.18f;
        out->climb = 0.45f;
        out->throttle = 0.95f;
        return;
    }

    /* Smooth proportional steering (zero twitchy weave!) */
    out->turn = f_clamp(best_ang * 1.65f, -0.85f, 0.85f);
    if (!best_los) {
        out->climb = 0.85f;
        out->pitch = 0.15f;
        out->throttle = 0.95f;
        return;
    }

    /* Dynamic elevation: swoop low on ground targets, match altitude on choppers */
    if (tgt->type == ENEMY_CHOPPER) {
        out->climb = f_clamp((tgt->z - gs->cam_h) * 0.04f, -0.5f, 0.7f);
    } else {
        out->climb = -0.55f;
    }

    float desired_hor = (float)CROSSHAIR_Y - (gs->cam_h - tgt_z) * (PROJ_SCALE / best_dist);
    out->pitch = f_clamp((desired_hor - 94.0f) / 54.0f, -1.0f, 1.0f);
    if (best_dist > 90.0f) out->throttle = 1.0f;
    else if (best_dist < 52.0f) out->throttle = 0.65f;

    /* Only fire when LOS is clear AND the center crosshair is lined up on the target! */
    float ang_err = f_abs(best_ang);
    float cur_sy = gs->base_horizon + (gs->cam_h - tgt_z) * (PROJ_SCALE / best_dist);
    float y_err = f_abs(cur_sy - (float)CROSSHAIR_Y);

    if (ang_err < 0.14f && y_err < 16.0f && best_dist >= 32.0f && best_dist < 135.0f) {
        out->fire_gun = 1;
    }
    if (ang_err < 0.18f && cur_sy >= 28.0f && cur_sy <= 156.0f &&
        best_dist >= 42.0f && best_dist < 135.0f) {
        out->fire_rocket = 1;
    }
}

static void damage_enemy(GameState *gs, int idx, int dmg, float hx, float hy, float hz) {
    Enemy *e = &gs->enemies[idx];
    if (!e->alive) return;
    e->hp = (int16_t)(e->hp - dmg);
    e->hit_flash = 5;
    if (e->hp <= 0) {
        e->alive = 0;
        gs->hit_marker_frames = 14;
        gs->hit_kill = 1;
        if (gs->locked_idx == idx) { gs->locked_idx = -1; gs->lock_valid = 0; }
        if (gs->enemies_alive > 0) gs->enemies_alive--;
        gs->kills++;
        gs->score += (e->type == ENEMY_CHOPPER) ? 500U :
                     (e->type == ENEMY_RADAR)   ? 350U : 250U;
        spawn_explosion(gs, e->x, e->y, e->z + 3.0f, 1);
        gs->shake_frames = 5;
        if (gs->enemies_alive == 0 && gs->sector_clear_timer == 0) {
            gs->sector_clear_timer = 90; /* ~3 s celebration */
            gs->score += 1000U;
        }
    } else {
        gs->hit_marker_frames = 7;
        gs->hit_kill = 0;
        spawn_particle(gs, hx, hy, hz, 2.0f, 6, 6, PART_SPARK);
    }
}

void game_update(GameState *gs, const uint8_t *hmap, const ControlInput *in, float dt, uint32_t frame) {
    dt = f_clamp(dt, 0.012f, 0.065f);

    if (gs->gun_muzzle_frames > 0) gs->gun_muzzle_frames--;
    if (gs->shake_frames > 0)      gs->shake_frames--;
    if (gs->warn_frames > 0)       gs->warn_frames--;
    if (gs->hit_marker_frames > 0) gs->hit_marker_frames--;
    if (gs->gun_cd > 0.0f)         gs->gun_cd -= dt;
    if (gs->rocket_cd > 0.0f)      gs->rocket_cd -= dt;

    if (gs->sector_clear_timer > 0) {
        gs->sector_clear_timer--;
        if (gs->sector_clear_timer == 0) gs->sector_advance = 1;
    }

    /* Smooth helicopter angular inertia (prevents abrupt right-then-left snaps) */
    float target_turn = in->turn * 1.05f;
    gs->turn_rate += (target_turn - gs->turn_rate) * f_clamp(dt * 3.5f, 0.0f, 1.0f);
    gs->yaw += gs->turn_rate * dt;
    if (gs->yaw >= TWO_PI_F) gs->yaw -= TWO_PI_F;
    if (gs->yaw < 0.0f)      gs->yaw += TWO_PI_F;

    float fwd_x = f_cos(gs->yaw);
    float fwd_y = f_sin(gs->yaw);
    float right_x = -fwd_y;
    float right_y =  fwd_x;

    float target_spd = 17.0f + in->throttle * 12.0f;
    gs->speed += (target_spd - gs->speed) * f_clamp(dt * 4.0f, 0.0f, 1.0f);
    gs->cam_x = torus_wrap(gs->cam_x + fwd_x * gs->speed * dt);
    gs->cam_y = torus_wrap(gs->cam_y + fwd_y * gs->speed * dt);

    /* Split valley-following clearance scan: swoops low into valleys, climbs ahead of peaks */
    uint8_t near_max = 0;
    for (int s = 0; s <= 24; s += 4) {
        float d = (float)s;
        for (int lane = -1; lane <= 1; lane++) {
            float lat = (float)lane * d * 0.20f;
            uint8_t h = sample_h(hmap, gs->cam_x + fwd_x * d + right_x * lat,
                                       gs->cam_y + fwd_y * d + right_y * lat);
            if (h > near_max) near_max = h;
        }
    }
    uint8_t far_max = 0;
    for (int s = 28; s <= 52; s += 6) {
        float d = (float)s;
        for (int lane = -1; lane <= 1; lane++) {
            float lat = (float)lane * d * 0.24f;
            uint8_t h = sample_h(hmap, gs->cam_x + fwd_x * d + right_x * lat,
                                       gs->cam_y + fwd_y * d + right_y * lat);
            if (h > far_max) far_max = h;
        }
    }
    float ref_h = (far_max > near_max + 18U)
        ? ((float)near_max * 0.55f + (float)far_max * 0.45f)
        : (float)near_max;
    float target_h = f_clamp(ref_h + 24.0f + in->climb * 24.0f, 52.0f, 272.0f);
    float prev_h = gs->cam_h;
    float alt_rate = (target_h > gs->cam_h) ? 4.2f : 2.2f;
    gs->cam_h += (target_h - gs->cam_h) * f_clamp(dt * alt_rate, 0.0f, 1.0f);

    /* Hard local collision floor: NEVER fly through mountains! */
    uint8_t local_max = sample_h(hmap, gs->cam_x, gs->cam_y);
    const float probes[7][2] = {
        {  3.0f,  0.0f }, { -3.0f,  0.0f },
        {  0.0f,  3.0f }, {  0.0f, -3.0f },
        {  6.0f,  0.0f }, { 11.0f,  0.0f }, { 16.0f, 0.0f }
    };
    for (int k = 0; k < 7; k++) {
        uint8_t h = sample_h(hmap,
                             gs->cam_x + fwd_x * probes[k][0] + right_x * probes[k][1],
                             gs->cam_y + fwd_y * probes[k][0] + right_y * probes[k][1]);
        if (h > local_max) local_max = h;
    }
    float min_safe_h = (float)local_max + 18.0f;
    if (gs->cam_h < min_safe_h) gs->cam_h = min_safe_h;
    if (gs->cam_h > 278.0f)     gs->cam_h = 278.0f;

    float climb = (gs->cam_h - prev_h) / dt;
    /* Nose pitch directly moves horizon (in->pitch < 0 dives nose down -> ground rises to center!) */
    float target_hor = f_clamp(94.0f + in->pitch * 54.0f - climb * 0.25f, 38.0f, 134.0f);
    gs->base_horizon += (target_hor - gs->base_horizon) * f_clamp(dt * 5.0f, 0.0f, 1.0f);

    gs->roll_px = (int)(gs->turn_rate * 20.0f);
    if (gs->roll_px > 20)  gs->roll_px = 20;
    if (gs->roll_px < -20) gs->roll_px = -20;

    /* Select target lock (closest alive enemy within forward FOV AND direct LOS) */
    int lock_idx = -1;
    float lock_score = 1e9f;
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &gs->enemies[i];
        if (!e->alive) continue;
        float dx = torus_delta(e->x, gs->cam_x);
        float dy = torus_delta(e->y, gs->cam_y);
        float d = f_sqrt(dx * dx + dy * dy);
        if (d > 155.0f || d < 8.0f) continue;
        float ang = f_abs(wrap_pi(f_atan2(dy, dx) - gs->yaw));
        if (ang > 0.52f) continue;
        if (!has_los(hmap, gs->cam_x, gs->cam_y, gs->cam_h, e->x, e->y, e->z + 5.0f)) continue;
        float s = d + ang * 40.0f;
        if (s < lock_score) { lock_score = s; lock_idx = i; }
    }
    gs->locked_idx = (int8_t)lock_idx;

    /* Physical crosshair ray slope: exact 3D direction through (160, CROSSHAIR_Y) */
    float aim_slope = (gs->base_horizon - (float)CROSSHAIR_Y) / PROJ_SCALE;

    /* Fire 20mm Gatling Gun — 100% boresighted to center crosshair (NO aimbot!) */
    if (in->fire_gun && gs->gun_cd <= 0.0f) {
        gs->gun_cd = 0.095f;
        gs->gun_muzzle_frames = 3;
        gs->gun_side ^= 1U;
        if (gs->gun_ammo > 0) gs->gun_ammo--;
        else gs->gun_ammo = 999;

        float side = gs->gun_side ? 1.6f : -1.6f;
        float sx = gs->cam_x + fwd_x * 4.0f + right_x * side;
        float sy = gs->cam_y + fwd_y * 4.0f + right_y * side;
        float sz = gs->cam_h - 3.0f;

        /* Converge left/right chin barrels onto the crosshair ray 65 units ahead */
        float tx = gs->cam_x + fwd_x * 65.0f;
        float ty = gs->cam_y + fwd_y * 65.0f;
        float tz = gs->cam_h + aim_slope * 65.0f;
        float dx = tx - sx;
        float dy = ty - sy;
        float dz = tz - sz;
        float d = f_sqrt(dx * dx + dy * dy + dz * dz);
        float inv = (d > 1.0f) ? (126.0f / d) : 126.0f;
        float vx = dx * inv + (rng_f(gs) - 0.5f) * 2.2f;
        float vy = dy * inv + (rng_f(gs) - 0.5f) * 2.2f;
        float vz = dz * inv + (rng_f(gs) - 0.5f) * 2.2f;
        spawn_proj(gs, sx, sy, sz, vx, vy, vz, 1.35f, PROJ_GATLING, -1);
    }

    /* Fire Hydra Homing Rockets — launch along nose/crosshair before homing */
    if (in->fire_rocket && gs->rocket_cd <= 0.0f && lock_idx >= 0) {
        gs->rocket_cd = 1.65f;
        gs->rocket_side ^= 1U;
        if (gs->rockets > 0) gs->rockets--;
        else gs->rockets = 16; /* auto-resupply on endless patrol */

        float side = gs->rocket_side ? 3.2f : -3.2f;
        float sx = gs->cam_x + fwd_x * 3.5f + right_x * side;
        float sy = gs->cam_y + fwd_y * 3.5f + right_y * side;
        float sz = gs->cam_h - 4.0f;
        float rl = f_sqrt(1.0f + aim_slope * aim_slope);
        float rsp = 68.0f / rl;
        spawn_proj(gs, sx, sy, sz,
                   fwd_x * rsp, fwd_y * rsp, aim_slope * rsp,
                   3.2f, PROJ_ROCKET, (int8_t)lock_idx);
        spawn_particle(gs, sx, sy, sz, 1.5f, 8, 2, PART_SMOKE);
    }

    /* Slow armor auto-repair below 25 so attract battle never dies out */
    if (gs->armor < 25 && (frame & 31U) == 0U) gs->armor++;

    /* Update enemies & enemy counter-fire */
    for (int i = 0; i < MAX_ENEMIES; i++) {
        Enemy *e = &gs->enemies[i];
        if (!e->alive) continue;
        if (e->hit_flash > 0)    e->hit_flash--;
        if (e->muzzle_flash > 0) e->muzzle_flash--;
        e->fire_cd -= dt;

        float dx = torus_delta(gs->cam_x, e->x);
        float dy = torus_delta(gs->cam_y, e->y);
        float dist = f_sqrt(dx * dx + dy * dy);

        if (e->type == ENEMY_CHOPPER) {
            /* Smooth canyon orbit patrol */
            e->yaw += 0.48f * dt * ((i & 1) ? 1.0f : -1.0f);
            float spd = 12.0f;
            e->vx = f_cos(e->yaw) * spd;
            e->vy = f_sin(e->yaw) * spd;
            e->x = torus_wrap(e->x + e->vx * dt);
            e->y = torus_wrap(e->y + e->vy * dt);
            float gh = (float)sample_h(hmap, e->x, e->y);
            float tgt_z = gh + 38.0f + 8.0f * f_sin((float)frame * 0.04f + (float)i);
            e->z += (tgt_z - e->z) * f_clamp(dt * 2.0f, 0.0f, 1.0f);
            if (e->z < gh + 20.0f) e->z = gh + 20.0f;

            if (e->fire_cd <= 0.0f && dist < 120.0f && dist > 14.0f &&
                has_los(hmap, e->x, e->y, e->z + 2.0f, gs->cam_x, gs->cam_y, gs->cam_h)) {
                e->fire_cd = 1.6f + rng_f(gs) * 1.1f;
                e->muzzle_flash = 4;
                float dz = gs->cam_h - e->z;
                float d3 = f_sqrt(dx * dx + dy * dy + dz * dz);
                if (d3 > 1.0f) {
                    float inv = 62.0f / d3;
                    spawn_proj(gs, e->x, e->y, e->z,
                               dx * inv + (rng_f(gs) - 0.5f) * 6.0f,
                               dy * inv + (rng_f(gs) - 0.5f) * 6.0f,
                               dz * inv + (rng_f(gs) - 0.5f) * 4.0f,
                               2.4f, PROJ_ENEMY_SHOT, -1);
                }
            }
        } else if (e->type == ENEMY_AA_GUN) {
            if (e->fire_cd <= 0.0f && dist < 138.0f && dist > 12.0f &&
                has_los(hmap, e->x, e->y, e->z + 6.0f, gs->cam_x, gs->cam_y, gs->cam_h)) {
                e->fire_cd = 1.5f + rng_f(gs) * 1.3f;
                e->muzzle_flash = 6;
                /* Lead-compensated AA flak burst into player flight path */
                float lead_t = f_clamp(dist / 66.0f, 0.25f, 1.65f);
                float tx = torus_delta(gs->cam_x + fwd_x * gs->speed * lead_t * 0.55f, e->x);
                float ty = torus_delta(gs->cam_y + fwd_y * gs->speed * lead_t * 0.55f, e->y);
                float tz = (gs->cam_h - e->z) + (rng_f(gs) - 0.5f) * 10.0f;
                tx += (rng_f(gs) - 0.5f) * 12.0f;
                ty += (rng_f(gs) - 0.5f) * 12.0f;
                float d3 = f_sqrt(tx * tx + ty * ty + tz * tz);
                if (d3 > 1.0f) {
                    float spd = 66.0f;
                    spawn_proj(gs, e->x, e->y, e->z + 6.0f,
                               (tx / d3) * spd, (ty / d3) * spd, (tz / d3) * spd,
                               d3 / spd, PROJ_AA_FLAK, -1);
                }
            }
        }
    }

    /* Update projectiles */
    for (int i = 0; i < MAX_PROJ_ENTS; i++) {
        Projectile *p = &gs->projs[i];
        if (!p->alive) continue;
        p->life -= dt;

        /* Homing guidance for Hydra rockets */
        if (p->kind == PROJ_ROCKET) {
            if (p->target_idx >= 0 && gs->enemies[p->target_idx].alive) {
                const Enemy *t = &gs->enemies[p->target_idx];
                float dx = torus_delta(t->x, p->x);
                float dy = torus_delta(t->y, p->y);
                float dz = (t->z + 3.0f) - p->z;
                float d3 = f_sqrt(dx * dx + dy * dy + dz * dz);
                if (d3 > 1.0f) {
                    float spd = 72.0f;
                    float tvx = (dx / d3) * spd;
                    float tvy = (dy / d3) * spd;
                    float tvz = (dz / d3) * spd;
                    float steer = f_clamp(dt * 4.5f, 0.0f, 1.0f);
                    p->vx += (tvx - p->vx) * steer;
                    p->vy += (tvy - p->vy) * steer;
                    p->vz += (tvz - p->vz) * steer;
                }
            }
            if ((p->smoke_timer++ & 1U) == 0U) {
                spawn_particle(gs, p->x, p->y, p->z, 1.2f, 11, 2, PART_SMOKE);
            }
        }

        p->x = torus_wrap(p->x + p->vx * dt);
        p->y = torus_wrap(p->y + p->vy * dt);
        p->z += p->vz * dt;

        /* Player hit check for enemy flak / shots */
        if (p->kind == PROJ_AA_FLAK || p->kind == PROJ_ENEMY_SHOT) {
            float pdx = torus_delta(gs->cam_x, p->x);
            float pdy = torus_delta(gs->cam_y, p->y);
            float pdz = gs->cam_h - p->z;
            float pd2 = pdx * pdx + pdy * pdy + pdz * pdz;
            if (p->life <= 0.0f || pd2 < 90.0f) {
                if (p->kind == PROJ_AA_FLAK) {
                    spawn_particle(gs, p->x, p->y, p->z, 2.5f, 16, 15, PART_FLAK_PUFF);
                } else {
                    spawn_particle(gs, p->x, p->y, p->z, 1.0f, 7, 6, PART_SPARK);
                }
                if (pd2 < 140.0f) {
                    gs->shake_frames = 7;
                    gs->warn_frames = 24;
                    if (gs->armor > 10) gs->armor = (int16_t)(gs->armor - 6);
                } else if (pd2 < 900.0f) {
                    gs->warn_frames = 14;
                }
                p->alive = 0;
                continue;
            }
        } else {
            /* Player weapon hit detection vs enemies */
            int hit = -1;
            float hit_r2 = (p->kind == PROJ_ROCKET) ? 64.0f : 49.0f;
            for (int e = 0; e < MAX_ENEMIES; e++) {
                if (!gs->enemies[e].alive) continue;
                float ex = torus_delta(gs->enemies[e].x, p->x);
                float ey = torus_delta(gs->enemies[e].y, p->y);
                float ez = (gs->enemies[e].z + 3.0f) - p->z;
                if (ex * ex + ey * ey + ez * ez < hit_r2) { hit = e; break; }
            }
            if (hit >= 0) {
                if (p->kind == PROJ_ROCKET) {
                    damage_enemy(gs, hit, 70, p->x, p->y, p->z);
                    spawn_explosion(gs, p->x, p->y, p->z, 1);
                    /* Splash damage */
                    for (int e = 0; e < MAX_ENEMIES; e++) {
                        if (e == hit || !gs->enemies[e].alive) continue;
                        float ex = torus_delta(gs->enemies[e].x, p->x);
                        float ey = torus_delta(gs->enemies[e].y, p->y);
                        if (ex * ex + ey * ey < 196.0f) {
                            damage_enemy(gs, e, 35, p->x, p->y, p->z);
                        }
                    }
                } else {
                    damage_enemy(gs, hit, 12, p->x, p->y, p->z);
                }
                p->alive = 0;
                continue;
            }
        }

        /* Terrain collision */
        uint8_t gh = sample_h(hmap, p->x, p->y);
        if (p->z <= (float)gh || p->life <= 0.0f) {
            if (p->kind == PROJ_ROCKET) {
                spawn_explosion(gs, p->x, p->y, (float)gh + 1.0f, 1);
                for (int e = 0; e < MAX_ENEMIES; e++) {
                    if (!gs->enemies[e].alive) continue;
                    float ex = torus_delta(gs->enemies[e].x, p->x);
                    float ey = torus_delta(gs->enemies[e].y, p->y);
                    if (ex * ex + ey * ey < 196.0f) {
                        damage_enemy(gs, e, 35, p->x, p->y, (float)gh + 2.0f);
                    }
                }
            } else if (p->kind == PROJ_AA_FLAK) {
                spawn_particle(gs, p->x, p->y, (float)gh + 2.0f, 2.0f, 14, 13, PART_FLAK_PUFF);
            } else {
                spawn_particle(gs, p->x, p->y, (float)gh + 1.0f, 2.0f, 6, 5, PART_SPARK);
            }
            p->alive = 0;
        }
    }

    /* Update particles */
    for (int i = 0; i < MAX_PARTICLES; i++) {
        Particle *pt = &gs->parts[i];
        if (!pt->alive) continue;
        pt->z += pt->vz * dt;
        pt->age++;
        if (pt->age >= pt->max_age) pt->alive = 0;
    }
}

static void add_projected(GameState *gs,
                          float wx, float wy, float wz,
                          float world_half_w, float world_half_h,
                          uint8_t kind, uint8_t anim, uint8_t flags,
                          float fwd_x, float fwd_y,
                          float right_x, float right_y,
                          int roll_fp, int *out_sx, int *out_sy, uint16_t *out_dist) {
    if (gs->num_draw_spr >= MAX_DRAW_SPR) return;

    float dx = torus_delta(wx, gs->cam_x);
    float dy = torus_delta(wy, gs->cam_y);
    float depth = dx * fwd_x + dy * fwd_y;
    if (depth < 5.0f || depth > 210.0f) return;

    float lat = dx * right_x + dy * right_y;
    float norm_x = lat / (depth * FOV_SCALE);
    if (norm_x < -1.25f || norm_x > 1.25f) return;

    int sx = 160 + (int)(norm_x * 160.0f);
    int col_hor = (int)gs->base_horizon + (((sx - 160) * roll_fp) >> 8);
    float inv_z = PROJ_SCALE / depth;
    int sy = col_hor + (int)((gs->cam_h - wz) * inv_z);

    int hw = (int)(world_half_w * inv_z);
    int hh = (int)(world_half_h * inv_z);
    int cap = 26;
    if (kind == SPR_GATLING || kind == SPR_ENEMY_SHOT) cap = 4;
    else if (kind == SPR_ROCKET || kind == SPR_AA_FLAK) cap = 6;
    else if (kind == SPR_SMOKE) cap = 9;
    else if (kind == SPR_FLAK_PUFF) cap = 15;
    else if (kind == SPR_EXPLOSION) cap = 18;
    else if (kind == SPR_SPARK) cap = 5;
    if (hw < 1) hw = 1;
    if (hh < 1) hh = 1;
    if (hw > cap) hw = cap;
    if (hh > cap) hh = cap;

    int x0 = sx - hw;
    int x1 = sx + hw;
    int y0 = sy - hh;
    int y1 = sy + hh;
    if (x1 < 0 || x0 >= LCD_W || y1 < 0 || y0 >= VIEW_H) return;

    if (out_sx)   *out_sx = sx;
    if (out_sy)   *out_sy = sy;
    if (out_dist) *out_dist = (uint16_t)depth;

    ProjectedSprite *sp = &gs->draw_spr[gs->num_draw_spr++];
    sp->sx = (int16_t)sx;
    sp->sy = (int16_t)sy;
    sp->x0 = (int16_t)(x0 < 0 ? 0 : x0);
    sp->x1 = (int16_t)(x1 >= LCD_W ? (LCD_W - 1) : x1);
    sp->y0 = (int16_t)(y0 < 0 ? 0 : y0);
    sp->y1 = (int16_t)(y1 >= VIEW_H ? (VIEW_H - 1) : y1);
    sp->half_w = (int16_t)hw;
    sp->half_h = (int16_t)hh;
    int zi = (int)depth;
    if (zi < 4) zi = 4;
    if (zi > 250) zi = 250;
    sp->z_u8 = (uint8_t)zi;
    sp->kind = kind;
    sp->anim = anim;
    sp->flags = flags;
}

void game_prepare_render(GameState *gs,
                         float fwd_x, float fwd_y,
                         float right_x, float right_y,
                         int roll_fp,
                         uint32_t frame) {
    gs->num_draw_spr = 0;
    gs->lock_valid = 0;
    gs->on_target = 0;

    /* 1. Enemies */
    for (int i = 0; i < MAX_ENEMIES; i++) {
        const Enemy *e = &gs->enemies[i];
        if (!e->alive) continue;
        uint8_t kind = (e->type == ENEMY_AA_GUN)  ? SPR_AA_GUN :
                       (e->type == ENEMY_RADAR)   ? SPR_RADAR  : SPR_CHOPPER;
        uint8_t anim = (e->type == ENEMY_AA_GUN)  ? (uint8_t)(e->muzzle_flash > 0 ? 1 : 0) :
                       (e->type == ENEMY_RADAR)   ? (uint8_t)((frame >> 4) & 1U) :
                                                    (uint8_t)((frame >> 1) & 1U);
        uint8_t flags = (uint8_t)((e->hit_flash ? 1U : 0U) | (e->muzzle_flash ? 2U : 0U));
        float hw = (e->type == ENEMY_CHOPPER) ? 9.0f : 6.5f;
        float hh = (e->type == ENEMY_CHOPPER) ? 5.5f : 7.0f;
        float cz = (e->type == ENEMY_CHOPPER) ? e->z : (e->z + 5.5f);

        int lx = 0, ly = 0;
        uint16_t ld = 0;
        int is_lock = (i == (int)gs->locked_idx);
        add_projected(gs, e->x, e->y, cz, hw, hh, kind, anim, flags,
                      fwd_x, fwd_y, right_x, right_y, roll_fp,
                      is_lock ? &lx : 0, is_lock ? &ly : 0, is_lock ? &ld : 0);
        if (is_lock && ld > 0 &&
            lx >= 16 && lx < LCD_W - 16 &&
            ly >= 16 && ly <= VIEW_H - 18) {
            gs->lock_sx = (int16_t)lx;
            gs->lock_sy = (int16_t)ly;
            gs->lock_dist = ld;
            gs->lock_valid = 1;
            if (f_abs((float)(lx - 160)) < 16.0f && f_abs((float)(ly - CROSSHAIR_Y)) < 16.0f) {
                gs->on_target = 1;
            }
        }
    }

    /* 2. Projectiles */
    for (int i = 0; i < MAX_PROJ_ENTS; i++) {
        const Projectile *p = &gs->projs[i];
        if (!p->alive) continue;
        uint8_t kind = (p->kind == PROJ_GATLING) ? SPR_GATLING :
                       (p->kind == PROJ_ROCKET)  ? SPR_ROCKET  :
                       (p->kind == PROJ_AA_FLAK) ? SPR_AA_FLAK : SPR_ENEMY_SHOT;
        float sz = (p->kind == PROJ_ROCKET)  ? 1.4f :
                   (p->kind == PROJ_AA_FLAK) ? 1.5f :
                   (p->kind == PROJ_GATLING) ? 0.75f : 1.0f;
        add_projected(gs, p->x, p->y, p->z, sz, sz, kind, (uint8_t)(frame & 3U), 0,
                      fwd_x, fwd_y, right_x, right_y, roll_fp, 0, 0, 0);
    }

    /* 3. Particles (explosions, smoke, flak puffs, sparks) */
    for (int i = 0; i < MAX_PARTICLES; i++) {
        const Particle *pt = &gs->parts[i];
        if (!pt->alive) continue;
        float frac = (float)pt->age / (float)(pt->max_age ? pt->max_age : 1);
        float s = (float)pt->size * (0.45f + frac * 0.75f);
        uint8_t kind = (pt->kind == PART_EXPLOSION) ? SPR_EXPLOSION :
                       (pt->kind == PART_SMOKE)     ? SPR_SMOKE :
                       (pt->kind == PART_FLAK_PUFF) ? SPR_FLAK_PUFF : SPR_SPARK;
        uint8_t anim = (uint8_t)(frac * 255.0f);
        add_projected(gs, pt->x, pt->y, pt->z, s, s, kind, anim, 0,
                      fwd_x, fwd_y, right_x, right_y, roll_fp, 0, 0, 0);
    }

    /* Sort far-to-near (insertion sort on <= 64 entries) */
    for (int i = 1; i < (int)gs->num_draw_spr; i++) {
        ProjectedSprite key = gs->draw_spr[i];
        int j = i - 1;
        while (j >= 0 && gs->draw_spr[j].z_u8 < key.z_u8) {
            gs->draw_spr[j + 1] = gs->draw_spr[j];
            j--;
        }
        gs->draw_spr[j + 1] = key;
    }

    /* Build per-2px-column occupancy bitmask */
    for (int c = 0; c < NUM_TERRAIN_COLS; c++) gs->col_mask[c] = 0ULL;
    for (int i = 0; i < (int)gs->num_draw_spr; i++) {
        uint64_t bit = 1ULL << i;
        int c0 = gs->draw_spr[i].x0 >> 1;
        int c1 = gs->draw_spr[i].x1 >> 1;
        if (c0 < 0) c0 = 0;
        if (c1 >= NUM_TERRAIN_COLS) c1 = NUM_TERRAIN_COLS - 1;
        for (int c = c0; c <= c1; c++) gs->col_mask[c] |= bit;
    }
}

void game_draw_sprites_col(const GameState *gs,
                           uint16_t col_idx,
                           int x_screen,
                           uint16_t *col_buf,
                           const uint8_t *col_z) {
    uint64_t mask = gs->col_mask[col_idx];
    while (mask) {
        int i = __builtin_ctzll(mask);
        mask &= mask - 1ULL;

        const ProjectedSprite *sp = &gs->draw_spr[i];
        if (x_screen < sp->x0 || x_screen > sp->x1) continue;

        uint8_t sz = sp->z_u8;

        if (sp->kind <= SPR_CHOPPER) {
            const uint8_t *bmp = (sp->kind == SPR_AA_GUN) ? g_spr_aa_gun[sp->anim & 1U] :
                                 (sp->kind == SPR_RADAR)  ? g_spr_radar[sp->anim & 1U] :
                                                            g_spr_chopper[sp->anim & 1U];
            int w = sp->half_w * 2 + 1;
            int h = sp->half_h * 2 + 1;
            int tx = ((x_screen - (sp->sx - sp->half_w)) * 16) / w;
            if ((unsigned)tx >= 16U) continue;
            int y_top = sp->sy - sp->half_h;
            int hit_flash = (sp->flags & 1U);
            /* Division-free vertical texture stepping (Q16 fixed-point) */
            uint32_t ty_step = (16U << 16) / (uint32_t)h;
            int32_t ty_acc = (int32_t)(sp->y0 - y_top) * (int32_t)ty_step;
            for (int y = sp->y0; y <= sp->y1; y++, ty_acc += (int32_t)ty_step) {
                if (sz > col_z[y]) continue;
                int ty = ty_acc >> 16;
                if ((unsigned)ty >= 16U) continue;
                uint8_t byte = bmp[(ty << 3) | (tx >> 1)];
                uint8_t pi = (tx & 1) ? (byte & 0x0FU) : (byte >> 4);
                if (pi == 0U) continue;
                col_buf[y] = hit_flash ? ((pi >= 11U) ? 0xFFFF : 0xFFE0) : g_spr_pal[pi];
            }
        } else {
            int dx = x_screen - sp->sx;
            int hw2 = sp->half_w * sp->half_w;
            if (hw2 < 1) hw2 = 1;
            int ndx2 = (dx * dx * 256) / hw2;
            int hh2 = sp->half_h * sp->half_h;
            if (hh2 < 1) hh2 = 1;
            /* Division-free vertical ellipse distance (Q12 reciprocal) */
            uint32_t inv_hh2 = (256U << 12) / (uint32_t)hh2;

            for (int y = sp->y0; y <= sp->y1; y++) {
                if (sz > col_z[y]) continue;
                int dy = y - sp->sy;
                int d2 = ndx2 + (int)(((uint32_t)(dy * dy) * inv_hh2) >> 12);
                if (d2 > 256) continue;

                uint16_t col;
                switch (sp->kind) {
                    case SPR_GATLING:
                        col = (d2 < 90) ? 0xFFFF : 0xFFE0;
                        break;
                    case SPR_ROCKET:
                        col = (d2 < 70) ? 0xFFFF : (d2 < 160) ? 0xFC80 : 0xE800;
                        break;
                    case SPR_AA_FLAK:
                        col = (d2 < 90) ? 0xFFE0 : 0xFA40;
                        break;
                    case SPR_ENEMY_SHOT:
                        col = (d2 < 90) ? 0xFFFF : 0xF800;
                        break;
                    case SPR_EXPLOSION: {
                        int edge = ((x_screen * 3 + y * 5 + (int)sp->anim) & 7);
                        if (d2 > 180 && edge < 3) continue; /* ragged fireball rim */
                        if (sp->anim < 95) {
                            col = (d2 < 65) ? 0xFFFF : (d2 < 150) ? 0xFFE0 : 0xFC00;
                        } else if (sp->anim < 180) {
                            col = (d2 < 80) ? 0xFFE0 : (d2 < 165) ? 0xFB20 : 0xA100;
                        } else {
                            if ((x_screen ^ y) & 1) continue;
                            col = (d2 < 110) ? 0x528A : 0x2945;
                        }
                        break;
                    }
                    case SPR_FLAK_PUFF: {
                        int edge = ((x_screen * 5 ^ y * 3) + (int)sp->anim) & 7;
                        if (d2 > 165 && edge < 4) continue; /* jagged flak puff */
                        if (sp->anim < 72 && d2 < 96) {
                            col = (d2 < 40) ? 0xFFE0 : 0xFD20; /* hot orange core burst */
                        } else {
                            col = (d2 < 110) ? 0x2104 : 0x4A49;
                        }
                        break;
                    }
                    case SPR_SMOKE: {
                        int h = ((x_screen * 7 ^ y * 13) + (int)sp->anim) & 3;
                        if (d2 > 130 && h != 0) continue; /* feathery dissipating rim */
                        if (sp->anim > 120 && ((x_screen ^ y) & 1)) continue;
                        if (d2 > 195) continue;
                        col = (sp->anim < 70) ? 0xBDF7 : (d2 < 90 ? 0x8410 : 0x5AEB);
                        break;
                    }
                    default: /* SPR_SPARK */
                        col = (d2 < 100) ? 0xFFFF : 0xFEA0;
                        break;
                }
                col_buf[y] = col;
            }
        }
    }
}

void game_draw_canopy_col(const GameState *gs, int x_screen, uint16_t *col_buf) {
    /* Subtle stealth RAH-66 canopy corner struts (top-left & top-right) */
    int edge_d = (x_screen < 160) ? x_screen : (LCD_W - 1 - x_screen);
    if (edge_d < 16) {
        int strut_y = 16 - edge_d;
        for (int y = 0; y < strut_y; y++) {
            col_buf[y] = (y == strut_y - 1) ? 0x4228 : 0x10A2;
        }
    }
    /* Sleek 2-px glare-shield lip right above cockpit dashboard */
    col_buf[VIEW_H - 2] = 0x39E7;
    col_buf[VIEW_H - 1] = 0x10A2;

    /* Player flak-hit red edge flash */
    if (gs->shake_frames > 2) {
        if (x_screen < 2 || x_screen >= LCD_W - 2) {
            for (int y = 0; y < VIEW_H - 2; y++) col_buf[y] = 0xF800;
        } else {
            col_buf[0] = 0xF800;
            col_buf[1] = 0xF800;
        }
    }

    /* Crisp diagonal X hitmarker around center crosshair (white = hit, red = kill) */
    if (gs->hit_marker_frames > 0) {
        int dx = x_screen - 160;
        int adx = dx < 0 ? -dx : dx;
        if (adx >= 4 && adx <= 9) {
            uint16_t hc = gs->hit_kill ? 0xF800 : 0xFFFF;
            int y0 = CROSSHAIR_Y - adx;
            int y1 = CROSSHAIR_Y + adx;
            col_buf[y0 + 1] = 0x1082;
            col_buf[y0]     = hc;
            col_buf[y1 + 1] = 0x1082;
            col_buf[y1]     = hc;
        }
    }

    /* Bright chin 20mm Gatling muzzle flash lighting up lower canopy edge */
    if (gs->gun_muzzle_frames > 0) {
        int mx = gs->gun_side ? 192 : 128;
        int dx = x_screen - mx;
        int adx = dx < 0 ? -dx : dx;
        if (adx < 8) {
            int fh = 9 - adx;
            int y_base = VIEW_H - 2;
            for (int i = 0; i < fh; i++) {
                int y = y_base - i;
                if (y < 0) break;
                col_buf[y] = (adx < 2 && i < 4) ? 0xFFFF :
                             (adx < 4 && i < 6) ? 0xFFE0 : 0xFC00;
            }
        }
    }
}
