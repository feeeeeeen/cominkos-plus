/*
 * SIMD kernels for the ESP32-S31 PIE (simd.h). 16 bytes per q register;
 * q registers are caller-saved scratch here (FreeRTOS saves them per task).
 * PIE instructions take only x8..x15 (s0, s1, a0..a5) as scalar operands.
 */

    .section .rodata.simd_masks
    .align 4
simd_mask_0f:
    .byte 0x0F
simd_mask_f0:
    .byte 0xF0

/*
 * uint32_t simd_interlace_4bpp_pie(const uint8_t* to, const uint8_t* from,
 *                                  uint8_t* interlaced, uint8_t* col_dirtyness,
 *                                  int blocks);
 * a0 to, a1 from, a2 interlaced (2 x 16 bytes per block), a3 col_dirtyness,
 * a4 blocks of 16 bytes (> 0). All 16-byte aligned. Returns non-zero when any
 * byte differs.
 *
 * Per block: X = T ^ F; col |= X; any |= X;
 *   lo = (T & 0F) << 4 | F & 0F      (pixel 2p:   to_lo << 4 | from_lo)
 *   hi = T & F0 | (F >> 4) & 0F      (pixel 2p+1: to_hi << 4 | from_hi)
 *   interlaced = zip(lo, hi)
 * F >> 4 is a 32-bit lane shift (esp.vsr.u32 by SAR = 4); the mask drops what
 * crosses from the neighbouring byte.
 */
    .section .text.simd_interlace_4bpp_pie, "ax"
    .global simd_interlace_4bpp_pie
    .type simd_interlace_4bpp_pie, @function
    .align 2
simd_interlace_4bpp_pie:
    la      a5, simd_mask_0f
    esp.vldbc.8.ip q6, a5, 0          # q6 = 0x0F x 16
    la      a5, simd_mask_f0
    esp.vldbc.8.ip q7, a5, 0          # q7 = 0xF0 x 16
    esp.zero.q q5                     # q5 = OR of all differences
    li      a5, 4
    esp.movx.w.sar a5
1:
    esp.vld.128.ip q0, a0, 16         # T
    esp.vld.128.ip q1, a1, 16         # F
    esp.xorq q2, q0, q1               # X
    esp.orq  q5, q5, q2
    esp.vld.128.ip q3, a3, 0          # col
    esp.orq  q3, q3, q2
    esp.vst.128.ip q3, a3, 16
    esp.andq q2, q0, q6               # (T & 0F) << 4 as four doublings:
    esp.vadd.u8 q2, q2, q2            # esp.vsl.32 does not give a plain
    esp.vadd.u8 q2, q2, q2            # shift (measured), and 15 x 16 fits
    esp.vadd.u8 q2, q2, q2            # a byte
    esp.vadd.u8 q2, q2, q2
    esp.andq q3, q1, q6               # F & 0F
    esp.orq  q2, q2, q3               # lo
    esp.andq q0, q0, q7               # T & F0
    esp.vsr.u32 q1, q1                # F >> 4
    esp.andq q1, q1, q6
    esp.orq  q0, q0, q1               # hi
    esp.vzip.8 q2, q0                 # q2 = lo0 hi0 .. lo7 hi7, q0 = lo8 hi8 ..
    esp.vst.128.ip q2, a2, 16
    esp.vst.128.ip q0, a2, 16
    addi    a4, a4, -1
    bnez    a4, 1b

    esp.movi.32.a q5, a0, 0
    esp.movi.32.a q5, a5, 1
    or      a0, a0, a5
    esp.movi.32.a q5, a5, 2
    or      a0, a0, a5
    esp.movi.32.a q5, a5, 3
    or      a0, a0, a5
    ret
    .size simd_interlace_4bpp_pie, . - simd_interlace_4bpp_pie

/*
 * void simd_area_rows_pie(const uint8_t* const* rows, const uint16_t* weights,
 *                         int taps, uint8_t* dst, int blocks);
 * a0 rows (taps pointers, any alignment), a1 weights (u16), a2 taps (> 0),
 * a3 dst (16-byte aligned), a4 blocks of 16 pixels (> 0).
 *
 * Per block of 16 pixels, 16-bit lanes in two halves (q0 pixels 0..7, q1
 * 8..15): acc = 128; for each tap: 16 bytes from the row (unaligned load:
 * two aligned loads joined at SAR_BYTE), widened to u16 by zipping with zero,
 * times the weight (broadcast), added. The high byte of each acc is the
 * result (acc >> 8): unzip takes the odd bytes.
 *
 * Scalar: t0 offset into the rows, t1 tap counter, t2 row pointer walk,
 * a5 load address and s0 weight walk (PIE operands must be x8..x15).
 */
    .section .rodata.simd_area_128
    .align 4
simd_u16_128:
    .short 128

    .section .text.simd_area_rows_pie, "ax"
    .global simd_area_rows_pie
    .type simd_area_rows_pie, @function
    .align 2
simd_area_rows_pie:
    addi    sp, sp, -16
    sw      s0, 12(sp)
    la      a5, simd_u16_128
    esp.vldbc.16.ip q7, a5, 0         # q7 = 128 x 8 (u16)
    li      a5, 0
    esp.movx.w.sar a5                 # vmul: no shift
    li      t0, 0
1:
    esp.orq q0, q7, q7                # acc = 128
    esp.orq q1, q7, q7
    mv      t1, a2
    mv      t2, a0
    mv      s0, a1
2:
    lw      a5, 0(t2)
    add     a5, a5, t0
    esp.ld.128.usar.ip q2, a5, 16     # aligned 16 at or below, SAR_BYTE = offset
    esp.vld.128.ip q5, a5, 0          # the next aligned 16
    esp.src.q q2, q2, q5              # the 16 bytes at the row position
    esp.zero.q q3
    esp.vzip.8 q2, q3                 # q2 = pixels 0..7 as u16, q3 = 8..15
    esp.vldbc.16.ip q4, s0, 2         # weight, broadcast
    esp.vmul.u16 q2, q2, q4
    esp.vmul.u16 q3, q3, q4
    esp.vadd.u16 q0, q0, q2
    esp.vadd.u16 q1, q1, q3
    addi    t2, t2, 4
    addi    t1, t1, -1
    bnez    t1, 2b

    esp.vunzip.8 q0, q1               # q1 = high bytes = acc >> 8
    esp.vst.128.ip q1, a3, 16
    addi    t0, t0, 16
    addi    a4, a4, -1
    bnez    a4, 1b

    lw      s0, 12(sp)
    addi    sp, sp, 16
    ret
    .size simd_area_rows_pie, . - simd_area_rows_pie

/*
 * void simd_lanczos_rows_pie(const uint8_t* const* rows, const int16_t* weights,
 *                            int taps, uint8_t* dst, int blocks);
 * a0 rows (any alignment), a1 weights (s16), a2 taps (> 0), a3 dst (16-byte
 * aligned), a4 blocks of 16 pixels (> 0).
 *
 * Each block in two passes of 8 pixels through QACC (8 x s16 products summed
 * wide): QACC = 1 x 8192 (the rounding half), then pixel (as s16) x weight
 * per tap; esp.srcmb.s16.qacc takes QACC >> 14 (saturated to s16), clamped to
 * 0..255; the low bytes of the two halves are the 16 results.
 *
 * Scalar: t0 offset, t1 tap counter, t2 row walk, t3 pass (0 low, 1 high),
 * a5 load address, s0 weight walk, s1 shift count / constants.
 */
    .section .rodata.simd_lanczos_consts
    .align 4
simd_s16_one:
    .short 1
simd_s16_half:
    .short 8192
simd_s16_255:
    .short 255

    .section .text.simd_lanczos_rows_pie, "ax"
    .global simd_lanczos_rows_pie
    .type simd_lanczos_rows_pie, @function
    .align 2
simd_lanczos_rows_pie:
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sw      s1, 8(sp)
    li      a5, 0
    esp.movx.w.sar a5
    la      a5, simd_s16_one
    esp.vldbc.16.ip q6, a5, 0         # q6 = 1 x 8
    la      a5, simd_s16_half
    esp.vldbc.16.ip q7, a5, 0         # q7 = 8192 x 8
    li      s1, 14
    li      t0, 0
1:
    li      t3, 0
3:
    esp.zero.qacc
    esp.vmulas.s16.qacc q6, q7        # QACC = 8192
    mv      t1, a2
    mv      t2, a0
    mv      s0, a1
2:
    lw      a5, 0(t2)
    add     a5, a5, t0
    esp.ld.128.usar.ip q2, a5, 16
    esp.vld.128.ip q5, a5, 0
    esp.src.q q2, q2, q5
    esp.zero.q q3
    esp.vzip.8 q2, q3                 # q2 = pixels 0..7, q3 = 8..15 (u16 = s16)
    beqz    t3, 4f
    esp.orq q2, q3, q3                # the high half on the second pass
4:
    esp.vldbc.16.ip q4, s0, 2
    esp.vmulas.s16.qacc q2, q4
    addi    t2, t2, 4
    addi    t1, t1, -1
    bnez    t1, 2b

    bnez    t3, 5f
    esp.srcmb.s16.qacc q0, s1, 1      # low half: QACC >> 14
    li      t3, 1
    j       3b
5:
    esp.srcmb.s16.qacc q1, s1, 1      # high half
    esp.zero.q q2
    la      a5, simd_s16_255
    esp.vldbc.16.ip q3, a5, 0
    esp.vmax.s16 q0, q0, q2
    esp.vmin.s16 q0, q0, q3
    esp.vmax.s16 q1, q1, q2
    esp.vmin.s16 q1, q1, q3
    esp.vunzip.8 q0, q1               # q0 = low bytes = the 16 results
    esp.vst.128.ip q0, a3, 16
    addi    t0, t0, 16
    addi    a4, a4, -1
    bnez    a4, 1b

    lw      s1, 8(sp)
    lw      s0, 12(sp)
    addi    sp, sp, 16
    ret
    .size simd_lanczos_rows_pie, . - simd_lanczos_rows_pie

/*
 * void simd_lanczos_rows_aligned_pie(...): simd_lanczos_rows_pie() for rows
 * that all start on 16 bytes (each tap is one aligned load, no join).
 */
    .section .text.simd_lanczos_rows_aligned_pie, "ax"
    .global simd_lanczos_rows_aligned_pie
    .type simd_lanczos_rows_aligned_pie, @function
    .align 2
simd_lanczos_rows_aligned_pie:
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sw      s1, 8(sp)
    li      a5, 0
    esp.movx.w.sar a5
    la      a5, simd_s16_one
    esp.vldbc.16.ip q6, a5, 0
    la      a5, simd_s16_half
    esp.vldbc.16.ip q7, a5, 0
    li      s1, 14
    li      t0, 0
1:
    # low half
    esp.zero.qacc
    esp.vmulas.s16.qacc q6, q7
    mv      t1, a2
    mv      t2, a0
    mv      s0, a1
2:
    lw      a5, 0(t2)
    add     a5, a5, t0
    esp.vld.128.ip q2, a5, 0
    esp.zero.q q3
    esp.vzip.8 q2, q3
    esp.vldbc.16.ip q4, s0, 2
    esp.vmulas.s16.qacc q2, q4
    addi    t2, t2, 4
    addi    t1, t1, -1
    bnez    t1, 2b
    esp.srcmb.s16.qacc q0, s1, 1
    # high half
    esp.zero.qacc
    esp.vmulas.s16.qacc q6, q7
    mv      t1, a2
    mv      t2, a0
    mv      s0, a1
3:
    lw      a5, 0(t2)
    add     a5, a5, t0
    esp.vld.128.ip q3, a5, 0
    esp.zero.q q2
    esp.vzip.8 q3, q2                 # q2 = pixels 8..15
    esp.vldbc.16.ip q4, s0, 2
    esp.vmulas.s16.qacc q2, q4
    addi    t2, t2, 4
    addi    t1, t1, -1
    bnez    t1, 3b
    esp.srcmb.s16.qacc q1, s1, 1

    esp.zero.q q2
    la      a5, simd_s16_255
    esp.vldbc.16.ip q3, a5, 0
    esp.vmax.s16 q0, q0, q2
    esp.vmin.s16 q0, q0, q3
    esp.vmax.s16 q1, q1, q2
    esp.vmin.s16 q1, q1, q3
    esp.vunzip.8 q0, q1
    esp.vst.128.ip q0, a3, 16
    addi    t0, t0, 16
    addi    a4, a4, -1
    bnez    a4, 1b

    lw      s1, 8(sp)
    lw      s0, 12(sp)
    addi    sp, sp, 16
    ret
    .size simd_lanczos_rows_aligned_pie, . - simd_lanczos_rows_aligned_pie
