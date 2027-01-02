# Comanche F411

A **31 KB bare-metal** Comanche-style voxel terrain combat engine running at **~30+ FPS** on a $3 STM32F411CE Black Pill and a salvaged Anet ET4 3D-printer TFT.

No HAL. No CMSIS. No libc. No external assets. Just C, raw ARM Thumb-2 assembly, and a 100 MHz Cortex-M4 pretending to be a 1992 PC.

<p align="center">
  <img src="docs/valley.png" width="32%" alt="Valley biome combat" />
  <img src="docs/combat.png" width="32%" alt="AA gun lock and gatling fire" />
  <img src="docs/canyon.png" width="32%" alt="Canyon biome rocket trail" />
</p>

## By the Numbers

| Metric | Value |
| --- | --- |
| Firmware ROM | **31,316 bytes** (`-ffreestanding -nostdlib -lgcc`) |
| SRAM | **118,940 / 131,072 bytes** (~12 KB stack headroom) |
| Display | 320×240 RGB565 (8-bit 8080 parallel, `320×192` 3D view + `48 px` cockpit) |
| Terrain | On-chip procedural 256×256 toroidal fBm + 36-step ray-cast shadows (4 biomes) |
| Frame Rate | **30–32 FPS** (engine benchmark on STM32F411CE @ 100 MHz) |
| Occlusion | Exact 192-byte per-column Z-buffer in Thumb-2 assembly |

## Hardware Era

> **1994–1995 PC CPU horsepower stuffed inside a late-80s memory envelope.**

| Spec | Comanche F411 | Historical Equivalent |
| --- | --- | --- |
| **ROM (`31 KB`)** | Entire engine + procedural world + sprites + cockpit | **1985–1990 cartridge** (smaller than *Super Mario Bros.* at 40 KB; ~150× smaller than 1992 *Comanche*) |
| **RAM (`119 / 128 KB`)** | Heightmap + shademap + HUD + game + MFD scratch | **1984–1990** (less than an Amiga 500's 512 KB, ~3× less than a 2001 GBA, 32× less than 1992 *Comanche*'s 4 MB) |
| **CPU (`100 MHz` M4F)** | Single-core FPU + Thumb-2 asm, **no GPU / no framebuffer** | **~1994–1995 DOS PC** (486DX4-100 / Pentium 90 class) — except ~45% of CPU time goes to bit-banging GPIO |

## What's Inside

- **Zero S-Bus contention:** Hot voxel & parallel-bus loops live in Flash (`.text.voxel_asm`) to run off the dedicated **I-Code bus + ART I-Cache** in parallel with SRAM data reads and GPIO writes — doubling throughput over `.ramfunc`.
- **Two-phase voxel ray-caster:** 34 near-field 2×2 Q8 bilinear steps with true water-plane intersection + 46 far-field single-`ldrb` LOD steps, 5-level atmospheric fog, and hashed water/lava shimmer.
- **Retro combat loop:** Ridge-mounted AA flak turrets (twin barrels + muzzle flash + lead-compensated flak), radar bunkers, orbiting attack choppers, alternating chin 20mm gatling gun tracers, homing rockets with smoke trails, and ragged fireballs — all division-free inside the sprite inner loops.
- **Minimal cockpit & staggered MFDs:** Updates one MFD per frame — live tactical radar, hull/rocket/kill/lamp status bar, and rolling attitude ball — while keeping the windshield HUD down to a crisp crosshair and target-lock brackets.
- **Autonomous ace AI:** Clean `ControlInput` struct (`src/game.h`) ready to swap in USB-C or physical GPIO controls.
- **Self-healing display bus:** Zero-stall register reassert every 64 frames and rapid ~10 Hz `PC13` fault LED blink in `Default_Handler`.

## Wiring (STM32F411CE ↔ Anet ET4 TFT)

| STM32 Pin | LCD Signal | Notes |
| --- | --- | --- |
| `PA0–PA7` | `DB0–DB7` | 8-bit 8080 data bus, atomic `BSRR`, Medium speed |
| `PB0` | `CS` | Active LOW |
| `PB1` | `DC / RS` | 0 = command, 1 = data |
| `PB9` | `WR` | Active LOW write strobe |
| `PB10` | `RST` | Active LOW reset |
| `PC13` | Onboard LED | ~1 Hz heartbeat = OK, ~10 Hz = fault |

`RD` is tied HIGH on the panel.

## Build, Flash & Emulate

Requires `arm-none-eabi-gcc` and `dfu-util` (plus a host C compiler for the emulator).

```sh
# Build firmware (build/comanche.bin, ~31 KB)
make

# Flash via USB DFU (hold BOOT0, tap NRST, release BOOT0)
make flash

# Build & run the pixel-exact host emulator (outputs PPM frames)
make emu
mkdir -p build/emu && ./build/emu_comanche build/emu
```

## Layout

```text
src/
  voxel_asm.S     Thumb-2 voxel ray-caster + 8080 parallel pixel pusher
  terrain_gen.c   On-chip procedural heightmap, ray-cast shadows, 4 biomes
  game.c          Combat engine, AI, projectiles, particles, Z-tested sprites
  cockpit.c       Static 48 px bezel + staggered radar / status / attitude MFDs
  sprites.h       16x16 4-bit-indexed enemy pixel art
  lcd.c           8-bit 8080 MIPI DCS driver + fast self-healing reassert
  main.c          Main loop, minimal HUD, sky/sun, sector loader
  fmath.h         Self-contained FPU trig, sqrt, atan2
  startup.c       Vector table, FPU enable, PC13 fault diagnostic
  system.c        100 MHz PLL + 1 kHz SysTick
tools/
  emu_comanche.c  Portable host renderer sharing terrain, game, and cockpit code
docs/             Emulator showcase frames
```

## License

MIT — see [LICENSE](LICENSE).
