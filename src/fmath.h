#ifndef FMATH_H
#define FMATH_H

#include <stdint.h>

#define PI_F      3.14159265359f
#define TWO_PI_F  6.28318530718f
#define HALF_PI_F 1.57079632679f

static inline float f_abs(float x) {
    return (x < 0.0f) ? -x : x;
}

static inline float f_clamp(float x, float lo, float hi) {
    if (x < lo) return lo;
    if (x > hi) return hi;
    return x;
}

static inline float wrap_pi(float a) {
    while (a >  PI_F) a -= TWO_PI_F;
    while (a < -PI_F) a += TWO_PI_F;
    return a;
}

static inline float f_sin(float x) {
    int k = (int)(x * (1.0f / TWO_PI_F) + (x >= 0.0f ? 0.5f : -0.5f));
    x -= (float)k * TWO_PI_F;
    if (x >  HALF_PI_F) x =  PI_F - x;
    if (x < -HALF_PI_F) x = -PI_F - x;
    float x2 = x * x;
    return x * (1.0f - x2 * (0.16666667f - x2 * (0.00833333f - x2 * 0.00019841f)));
}

static inline float f_cos(float x) {
    return f_sin(x + HALF_PI_F);
}

static inline float f_sqrt(float x) {
    if (x <= 0.0f) return 0.0f;
#if defined(__arm__) && defined(__ARM_FP)
    float r;
    __asm__ volatile("vsqrt.f32 %0, %1" : "=t"(r) : "t"(x));
    return r;
#else
    /* Fast IEEE-754 seed + 3 Newton-Raphson iterations */
    union { float f; uint32_t u; } v;
    v.f = x;
    v.u = 0x1FBD1DF5U + (v.u >> 1);
    float r = v.f;
    r = 0.5f * (r + x / r);
    r = 0.5f * (r + x / r);
    r = 0.5f * (r + x / r);
    return r;
#endif
}

static inline float f_atan2(float y, float x) {
    float ax = f_abs(x);
    float ay = f_abs(y);
    float maxv = (ax > ay) ? ax : ay;
    if (maxv < 1e-6f) return 0.0f;
    float minv = (ax > ay) ? ay : ax;
    float a = minv / maxv;
    float s = a * a;
    /* Minimax polynomial on [0, 1], max error < 0.0015 rad */
    float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
    if (ay > ax) r = HALF_PI_F - r;
    if (x < 0.0f) r = PI_F - r;
    if (y < 0.0f) r = -r;
    return r;
}

static inline uint32_t half565(uint16_t c) {
    return (uint32_t)((c & 0xF7DEU) >> 1);
}

#endif /* FMATH_H */
