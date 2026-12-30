#ifndef TERRAIN_GEN_H
#define TERRAIN_GEN_H

#include <stdint.h>

#define TERRAIN_SIZE        256
#define TERRAIN_WATER_LEVEL 28
#define NUM_BIOMES          4U

typedef struct {
    const char *name;
    uint16_t fog_color;
    uint16_t glint_color;
    uint16_t sun_core;
    uint16_t sun_halo;
    uint16_t sky_lut[240];
} BiomeConfig;

/*
 * Procedurally generates a seamless toroidal 256x256 canyon terrain directly
 * into SRAM with pre-baked 24-step ray-cast sun shadows and biome palette:
 *   heightmap       : 65536 bytes (28 = water/lava, 32..248 = land)
 *   shademap_packed : 32768 bytes (2x 4-bit shade values per byte; even x low nibble)
 *   palette256      : 256 RGB565 entries indexed by ((h & 0xF0) | shade_4bit)
 *   out_biome       : biome name, fog/glint/sun colors, 240-row sky gradient LUT
 */
void terrain_generate(uint8_t *heightmap,
                      uint8_t *shademap_packed,
                      uint16_t *palette256,
                      BiomeConfig *out_biome,
                      uint32_t biome_id,
                      uint32_t seed);

#endif /* TERRAIN_GEN_H */
