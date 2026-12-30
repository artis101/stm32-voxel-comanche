.syntax unified
.cpu cortex-m4
.fpu fpv4-sp-d16
.thumb

/*
 * High-speed raw ARM Thumb-2 assembly inner loops for Comanche Voxel Space.
 * Placed in .text.voxel_asm so STM32F411's dedicated I-Code bus + zero-wait
 * ART Instruction Cache executes instructions in parallel with S-Bus SRAM
 * data reads and AHB1 GPIO writes (ZERO S-Bus contention!).
 *
 * Optimizations:
 *   - lcd_push_2col_asm: pushes 240 horizontal (col_l[y], col_r[y]) pairs
 *     for CASET(x, x+1) with calibrated 1+2 NOP timing (~95-100 ns/byte)
 *   - voxel_render_col_asm: Two-phase LOD with smooth water-plane intersection
 *       Phase 1 (near_steps): 2x2 Q8 bilinear height interpolation in SRAM
 *       Phase 2 (far_steps):  ultra-lean 1-LDRB nearest-neighbor loop in SRAM
 *     Zero stack spills inside both hot loops (s0..s12 caller-saved VFP scratch).
 */

.section .text.voxel_asm, "ax", %progbits

/* ============================================================================
 * void lcd_push_2col_asm(const uint16_t *col_l,
 *                        const uint16_t *col_r,
 *                        uint32_t count)
 * ============================================================================ */
.global lcd_push_2col_asm
.type   lcd_push_2col_asm, %function
.align  2
lcd_push_2col_asm:
    cmp     r2, #0
    beq     .Lpush2_ret
    push    {r4-r9, lr}
    ldr     r3, =0x40020018      /* GPIOA->BSRR */
    ldr     r4, =0x40020418      /* GPIOB->BSRR */
    mov.w   r5, #0x00FF0000      /* Clear PA0..PA7 */
    mov.w   r6, #0x02000000      /* PB9 LOW  (WR active) */
    mov.w   r7, #0x00000200      /* PB9 HIGH (WR idle) */

.align 2
.Lpush2_loop:
    ldrh    r8, [r0], #2         /* left pixel */
    ldrh    r9, [r1], #2         /* right pixel */

    /* Left pixel high byte */
    ubfx    r12, r8, #8, #8
    orr     r12, r12, r5
    str     r12, [r3]
    nop
    str     r6, [r4]
    nop
    nop
    str     r7, [r4]

    /* Left pixel low byte */
    uxtb    r12, r8
    orr     r12, r12, r5
    str     r12, [r3]
    nop
    str     r6, [r4]
    nop
    nop
    str     r7, [r4]

    /* Right pixel high byte */
    ubfx    r12, r9, #8, #8
    orr     r12, r12, r5
    str     r12, [r3]
    nop
    str     r6, [r4]
    nop
    nop
    str     r7, [r4]

    /* Right pixel low byte */
    uxtb    r12, r9
    orr     r12, r12, r5
    str     r12, [r3]
    nop
    str     r6, [r4]
    nop
    nop
    str     r7, [r4]

    subs    r2, r2, #1
    bne     .Lpush2_loop

    pop     {r4-r9, pc}
.Lpush2_ret:
    bx      lr
.size lcd_push_2col_asm, .-lcd_push_2col_asm


/* ============================================================================
 * int voxel_render_col_asm(uint16_t *col_buf,
 *                          const uint8_t *hmap,
 *                          const uint8_t *shademap_packed,
 *                          const VoxelColArgs *args)
 *
 * VoxelColArgs layout (52 bytes):
 *   +0  : int32_t  u              (16.16 fixed-point start U)
 *   +4  : int32_t  v              (16.16 fixed-point start V)
 *   +8  : int32_t  du_q           (16.16 quarter-voxel step dU = du/4)
 *   +12 : int32_t  dv_q           (16.16 quarter-voxel step dV = dv/4)
 *   +16 : int32_t  cam_h_q8       (Q8 camera altitude = cam_h * 256)
 *   +20 : int32_t  horizon        (per-column horizon Y, roll-adjusted)
 *   +24 : const uint32_t *steps   ([15:0]=inv_z_q8, [20:16]=step_mul, [23:21]=fog, [31:24]=z_u8)
 *   +28 : uint32_t num_steps      ([15:0]=near_steps, [31:16]=far_steps)
 *   +32 : uint32_t water_anim
 *   +36 : const uint16_t *palette (256-entry RGB565 biome palette in SRAM)
 *   +40 : uint32_t fog_half       ((fog_color & 0xF7DE) >> 1)
 *   +44 : uint32_t glint_half     ((glint_color & 0xF7DE) >> 1)
 *   +48 : uint8_t  *col_z         (192-byte per-column Z-buffer)
 *
 * VFP scratch assignments (caller-saved s0..s13):
 *   s0  = col_buf
 *   s1  = near_end
 *   s2  = water_anim
 *   s3  = fog_half
 *   s4  = idx00 / orig color
 *   s5  = palette ptr
 *   s6  = glint_half
 *   s7  = h_int (interpolated or nearest height)
 *   s8  = step_word
 *   s9  = fx / shade temp
 *   s10 = h00 (for water check)
 *   s11 = fy
 *   s12 = far_end
 *   s13 = col_z ptr
 * ============================================================================ */
.global voxel_render_col_asm
.type   voxel_render_col_asm, %function
.align  2
voxel_render_col_asm:
    push    {r4-r11, lr}

    vmov    s0, r0               /* s0 = col_buf */

    ldm     r3, {r4-r10}         /* r4=u, r5=v, r6=du_q, r7=dv_q, r8=cam_h_q8, r9=horizon, r10=steps */
    ldr     r11, [r3, #28]       /* packed near_steps[15:0] | far_steps[31:16] */
    uxth    r12, r11             /* near_steps */
    lsr     r11, r11, #16        /* far_steps */
    add     r12, r10, r12, lsl #2 /* near_end */
    vmov    s1, r12
    add     r11, r12, r11, lsl #2 /* far_end */
    vmov    s12, r11

    ldr     r12, [r3, #32]       /* water_anim */
    vmov    s2, r12
    ldr     r12, [r3, #36]       /* palette ptr */
    vmov    s5, r12
    ldr     r12, [r3, #40]       /* fog_half */
    vmov    s3, r12
    ldr     r12, [r3, #44]       /* glint_half */
    vmov    s6, r12
    ldr     r12, [r3, #48]       /* col_z ptr */
    vmov    s13, r12

    mov     r3, r4               /* r3 = u */
    mov     r4, r5               /* r4 = v */
    mov     r5, r6               /* r5 = du_q */
    mov     r6, r7               /* r6 = dv_q */
    mov     r7, r8               /* r7 = cam_h_q8 */
    mov     r8, r9               /* r8 = horizon */
    mov     r9, r10              /* r9 = steps_ptr */
    movs    r11, #192            /* r11 = y_top = VIEW_H (192) */

    vmov    r0, s1
    cmp     r9, r0
    bhs     .Lvox_far_entry

/* ---------- Phase 1: Near-field 2x2 Q8 bilinear interpolation ---------- */
.align 2
.Lvox_near_loop:
    ldr     lr, [r9], #4
    vmov    s8, lr

    ubfx    r12, lr, #16, #5     /* step_mul */
    mla     r3, r5, r12, r3
    mla     r4, r6, r12, r4

    ubfx    r0,  r3, #16, #8     /* ix */
    ubfx    r10, r4, #16, #8     /* iy */
    ubfx    r12, r3, #12, #4     /* fx */
    vmov    s9,  r12
    ubfx    r12, r4, #12, #4     /* fy */
    vmov    s11, r12

    orr     r12, r0, r10, lsl #8 /* idx00 */
    vmov    s4, r12

    ldrb    lr, [r1, r12]        /* h00 */
    add     r0, r0, #1
    and     r0, r0, #0xFF
    orr     r12, r0, r10, lsl #8
    ldrb    r12, [r1, r12]       /* h10 */
    sub     r12, r12, lr
    vmov    r0, s9
    lsl     lr, lr, #4
    mla     lr, r12, r0, lr      /* h_top */

    add     r10, r10, #1
    and     r10, r10, #0xFF
    lsl     r10, r10, #8
    ubfx    r0, r3, #16, #8
    orr     r12, r0, r10
    ldrb    r12, [r1, r12]       /* h01 */
    add     r0, r0, #1
    and     r0, r0, #0xFF
    orr     r10, r0, r10
    ldrb    r10, [r1, r10]       /* h11 */
    sub     r10, r10, r12
    vmov    r0, s9
    lsl     r12, r12, #4
    mla     r12, r10, r0, r12    /* h_bot */

    sub     r12, r12, lr
    vmov    r0, s11
    lsl     lr, lr, #4
    mla     r10, r12, r0, lr     /* h_q8 */

    /* True water-plane intersection at WATER_Q8 = 28 << 8 = 0x1C00 */
    movw    r12, #0x1C00
    cmp     r10, r12
    ittt    le
    movle   r10, r12
    movle   r0, #1
    vmovle  s10, r0              /* is_water = 1 */
    itt     gt
    movgt   r0, #0
    vmovgt  s10, r0              /* is_water = 0 */

    vmov    lr, s8
    sub     r12, r7, r10
    uxth    r0, lr
    mul     r12, r12, r0
    add     r12, r8, r12, asr #16 /* sy */

    cmp     r12, r11
    bge     .Lvox_near_next

    lsr     r10, r10, #8         /* h_int */
    vmov    s7, r10
    b       .Lvox_draw_common

.Lvox_near_next:
    vmov    r0, s1
    cmp     r9, r0
    blo     .Lvox_near_loop

/* ---------- Phase 2: Mid/far-field ultra-lean 1-LDRB loop ---------- */
.Lvox_far_entry:
    vmov    r0, s12
    cmp     r9, r0
    bhs     .Lvox_done

.align 2
.Lvox_far_loop:
    ldr     lr, [r9], #4
    ubfx    r12, lr, #16, #5     /* step_mul */
    mla     r3, r5, r12, r3
    mla     r4, r6, r12, r4

    ubfx    r0,  r3, #16, #8     /* ix */
    ubfx    r10, r4, #16, #8     /* iy */
    orr     r0,  r0, r10, lsl #8 /* idx00 */
    ldrb    r10, [r1, r0]        /* h (single SRAM read) */
    vmov    s4,  r0              /* stash idx00 */
    /* Clamp underwater height to flat water plane (28) */
    cmp     r10, #28
    itt     le
    movle   r10, #28
    movle   r0, #1
    it      gt
    movgt   r0, #0
    vmov    s10, r0              /* is_water flag */
    sub     r12, r7, r10, lsl #8 /* cam_h_q8 - (h << 8) */
    uxth    r0,  lr              /* inv_z_q8 */
    mul     r12, r12, r0
    add     r12, r8, r12, asr #16 /* sy */

    cmp     r12, r11             /* occluded fast path */
    bge     .Lvox_far_next

    vmov    s8, lr
    vmov    s7, r10              /* h_int = h */
    b       .Lvox_draw_common

.Lvox_far_next:
    vmov    r0, s12
    cmp     r9, r0
    blo     .Lvox_far_loop
    b       .Lvox_done

/* ---------- Shared shade / water glint / fog / fill ---------- */
.align 2
.Lvox_draw_common:
    cmp     r12, #0
    it      lt
    movlt   r12, #0

    /* Unpack 4-bit shade from SRAM shademap_packed[idx00 >> 1] */
    vmov    r0, s4
    lsr     r10, r0, #1
    ldrb    r10, [r2, r10]
    tst     r0, #1
    it      ne
    lsrne   r10, r10, #4
    and     r10, r10, #0x0F

    /* Elevation band: s10 == 1 => water/lava band 0x10;
     * land voxels with 28 < h_int < 32 clamp to bank band 0x20 (never flash water!) */
    vmov    r0, s7               /* h_int */
    vmov    s9, r10              /* save shade */
    vmov    r10, s10             /* is_water flag */
    cmp     r10, #0
    beq     .Lvox_land_band
    movs    r0, #0x10
    b       .Lvox_pal_lookup
.Lvox_land_band:
    and     r0, r0, #0xF0
    cmp     r0, #0x20
    it      lo
    movlo   r0, #0x20
.Lvox_pal_lookup:
    vmov    r10, s9
    orr     r0, r0, r10
    vmov    r10, s5
    ldrh    r0, [r10, r0, lsl #1]

    /* Subtle organic non-striped shimmer on water / lava voxels */
    vmov    r10, s10             /* is_water flag */
    cmp     r10, #0
    beq     .Lvox_fog
    ubfx    r10, r3, #16, #8     /* ix */
    add     r10, r10, r10, lsl #2/* ix * 5 */
    vmov    s7, r10
    ubfx    r10, r4, #16, #8     /* iy */
    add     r10, r10, r10, lsl #3/* iy * 9 */
    add     r10, r10, r10, lsl #1/* wait: iy * 27, great hash! */
    vmov    lr, s7
    eor     r10, r10, lr         /* (ix*5) ^ (iy*27) */
    vmov    lr, s2               /* water_anim */
    add     r10, r10, lr
    vmov    lr, s8               /* restore step_word before branch! */
    tst     r10, #15
    bne     .Lvox_fog
    movw    r10, #0xF7DE
    and     r0, r0, r10
    vmov    r10, s6
    add     r0, r10, r0, lsr #1

.Lvox_fog:
    /* 5-level atmospheric fog (lr[23:21] = 0..4) */
    ubfx    r10, lr, #21, #3
    cmp     r10, #0
    beq     .Lvox_fill
    vmov    s4, r0
    cmp     r10, #2
    movw    r10, #0xF7DE         /* preserves flags */
    vmov    lr, s3               /* fog_half (preserves flags) */
    and     r0, r0, r10
    add     r0, lr, r0, lsr #1   /* 50% haze */
    beq     .Lvox_fill
    blo     .Lvox_fog25
    and     r0, r0, r10
    add     r0, lr, r0, lsr #1   /* 75% haze */
    vmov    lr, s8
    ubfx    lr, lr, #21, #3
    cmp     lr, #4
    bne     .Lvox_fill
    vmov    lr, s3
    and     r0, r0, r10
    add     r0, lr, r0, lsr #1   /* 87.5% haze */
    b       .Lvox_fill
.Lvox_fog25:
    vmov    lr, s4
    and     r0, r0, r10
    and     lr, lr, r10
    lsr     r0, r0, #1
    add     r0, r0, lr, lsr #1

.Lvox_fill:
    vmov    r10, s0
    add     lr, r10, r12, lsl #1
    add     r10, r10, r11, lsl #1
.Lvox_fill_loop:
    strh    r0, [lr], #2
    cmp     lr, r10
    blo     .Lvox_fill_loop

    /* Record exact integer depth z_u8 (step_word >> 24) into col_z[sy .. y_top-1] */
    vmov    r0, s8
    lsr     r0, r0, #24
    vmov    r10, s13
    add     lr, r10, r12
    add     r10, r10, r11
.Lvox_zfill_loop:
    strb    r0, [lr], #1
    cmp     lr, r10
    blo     .Lvox_zfill_loop

    mov     r11, r12
    cmp     r11, #0
    beq     .Lvox_done

    /* Resume the appropriate LOD phase */
    vmov    r0, s1
    cmp     r9, r0
    blo     .Lvox_near_loop
    vmov    r0, s12
    cmp     r9, r0
    blo     .Lvox_far_loop

.Lvox_done:
    mov     r0, r11
    pop     {r4-r11, pc}
.size voxel_render_col_asm, .-voxel_render_col_asm
