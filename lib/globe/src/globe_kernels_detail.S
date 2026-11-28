// The Earth texture's per-pixel detail (globe_kernels.cpp, detailBlocksC; docs/EARTH_TEXTURE.md
// 6.2) for the ESP32-P4, in scalar integer instructions: built for the P4 only, with -DGLOBE_PIE;
// globe_kernels.cpp calls it through detailBlocks(), which keeps the C as the reference.
// tools/globe_pie_check compares the two bit for bit under qemu.
//
// void globe_detail_asm(const DetailArgs* a);
//
// For each block and each of its rows r0 .. r0 + rows - 1: the row's blend (expandRow565C's: the
// columns' step d >> 2 and the first pixel's centre c0 + (step >> 1)), the place on the face and
// the rays' green at its first pixel (a + r ar, steps ak + r akr), then its four pixels: the
// texel (i0, j0) = (iu >> 5, iv >> 5) and its neighbours' greens (each & 0x7E0, a step 32), the
// lerps top = g00 32 + (g01 - g00) fu, bottom the same, g = top 32 + (bottom - top) fv; dg =
// ((g - y) m) >> 7, dh = dg >> 1, the channels V + dh + t, V + dg + t, V + dh + t, each clamped to
// its range (out of line, after the function: in range nearly always), packed as expandRow565C
// packs them. The C's
// sums are all int32 that never overflow (DetailBlock's ranges), so the bits are the same.
//
// Registers through a row's pixels: a0 the args, a1 the face, a2 the texture's row bytes, a3 m,
// a4 the row's first pixel, a5 its dither (4 words), a6 0xF800; s0 s1 s2 iu iv y, s3 s4 s5 their
// steps, s6 s7 s8 the blend's r g b, s9 s10 s11 their steps; ra the row (r). t0-t6 a7 scratch.
// The block and the blocks left are on the stack. ilp32: s0-s11 and ra saved. No hardware loops.

#if defined(__riscv) && defined(GLOBE_PIE)

// DetailArgs (globe_kernels.h, static_asserted in globe_kernels.cpp).
.equ DA_blocks, 0
.equ DA_n, 4
.equ DA_cols, 8
.equ DA_chan, 12
.equ DA_rowStride, 16
.equ DA_rowBytes, 20
.equ DA_stride, 24
.equ DA_r0, 28
.equ DA_rows, 32
.equ DA_swap, 36
.equ DA_th, 40

// DetailBlock.
.equ DB_face, 0
.equ DB_px, 4
.equ DB_col, 8
.equ DB_m, 12
.equ DB_iu, 16
.equ DB_iuK, 20
.equ DB_iuR, 24
.equ DB_iuKR, 28
.equ DB_iv, 32
.equ DB_ivK, 36
.equ DB_ivR, 40
.equ DB_ivKR, 44
.equ DB_y, 48
.equ DB_yK, 52
.equ DB_yR, 56
.equ DB_yKR, 60
.equ DB_SIZE, 64

// The stack.
.equ DS_RA, 0
.equ DS_S, 4          // s0-s11
.equ DS_BLK, 52       // the block
.equ DS_LEFT, 56      // the blocks left, this one too
.equ DS_REND, 60      // r0 + rows
.equ DS_SIZE, 64

// Pixel k of the row; last: the row's last (nothing moved on after it).
.macro DPIX k, swap, last
    srai        t0, s0, 5                   // i0
    srai        t1, s1, 5                   // j0
    andi        t2, s0, 31                  // fu
    mul         t1, t1, a2                  // j0 row bytes
    andi        t3, s1, 31                  // fv
    slli        t0, t0, 2
    add         t1, t1, a1
    add         t0, t0, t1                  // texel (i0, j0)
    lhu         t4, 0(t0)
    lhu         t5, 4(t0)
    add         t0, t0, a2                  // (i0, j0 + 1)
    lhu         t6, 0(t0)
    lhu         a7, 4(t0)
    andi        t4, t4, 0x7E0               // their greens, a step 32
    andi        t5, t5, 0x7E0
    andi        t6, t6, 0x7E0
    andi        a7, a7, 0x7E0
    sub         t5, t5, t4
    sub         a7, a7, t6
    mul         t5, t5, t2                  // (g01 - g00) fu
    mul         a7, a7, t2
    slli        t4, t4, 5
    slli        t6, t6, 5
    add         t4, t4, t5                  // top
    add         t6, t6, a7                  // bottom
    sub         t6, t6, t4
    mul         t6, t6, t3                  // (bottom - top) fv
    slli        t4, t4, 5
    lw          t5, 4*\k(a5)                // the dither
    add         t4, t4, t6                  // g, 2^-15 of a step
    sub         t4, t4, s2                  // less the rays'
    mul         t4, t4, a3
    srai        t4, t4, 7                   // dg
    srai        t6, t4, 1                   // dh
    add         t4, t4, t5
    add         t6, t6, t5
    add         t5, t6, s6                  // red
    add         t4, t4, s7                  // green
    add         t6, t6, s8                  // blue
    or          t0, t5, t6
    srli        t1, t4, 20
    srli        t0, t0, 19
    or          t0, t0, t1
    bnez        t0, .Ldc\@                  // a channel out of its range
.Ldk\@:
    srli        t5, t5, 3
    srli        t4, t4, 9
    and         t5, t5, a6
    andi        t4, t4, 0x7E0
    srli        t6, t6, 14
    or          t5, t5, t4
    or          t5, t5, t6
  .if \swap
    slli        t0, t5, 8
    srli        t5, t5, 8
    or          t5, t5, t0
  .endif
    sh          t5, 2*\k(a4)
  .if \last == 0
    add         s0, s0, s3
    add         s1, s1, s4
    add         s2, s2, s5
    add         s6, s6, s9
    add         s7, s7, s10
    add         s8, s8, s11
  .endif
    .pushsection .text, 1                   // after the function: out of line, within a branch
.Ldc\@:
    // Each channel into 0 .. 2^19 - 1 (red, blue) or 2^20 - 1 (green).
    bgez        t5, 1f
    li          t5, 0
1:
    bgez        t4, 2f
    li          t4, 0
2:
    bgez        t6, 3f
    li          t6, 0
3:
    li          t0, (32 << 14) - 1
    ble         t5, t0, 4f
    mv          t5, t0
4:
    ble         t6, t0, 5f
    mv          t6, t0
5:
    li          t0, (64 << 14) - 1
    ble         t4, t0, 6f
    mv          t4, t0
6:
    j           .Ldk\@
    .popsection
.endm

// Every block's rows; t6 the block, ra the row.
.macro DBLOCKS swap
.Ldb\@:
    lw          t6, DS_BLK(sp)
    lw          ra, DA_r0(a0)
    lw          a1, DB_face(t6)
    lw          a3, DB_m(t6)
.Ldr\@:
    // The blend's columns: channel c at cols + 4 (r rowStride + col + c chanStride).
    lw          t0, DA_rowStride(a0)
    lw          t1, DB_col(t6)
    mul         t0, t0, ra
    lw          t2, DA_cols(a0)
    add         t0, t0, t1
    lw          t3, DA_chan(a0)
    slli        t0, t0, 2
    add         t0, t0, t2
    slli        t3, t3, 2
    lw          s6, 0(t0)
    lw          t1, 4(t0)
    add         t0, t0, t3
    lw          s7, 0(t0)
    lw          t2, 4(t0)
    add         t0, t0, t3
    lw          s8, 0(t0)
    lw          t4, 4(t0)
    sub         s9, t1, s6
    sub         s10, t2, s7
    sub         s11, t4, s8
    srai        s9, s9, 2                   // the steps
    srai        s10, s10, 2
    srai        s11, s11, 2
    srai        t1, s9, 1
    srai        t2, s10, 1
    srai        t4, s11, 1
    add         s6, s6, t1                  // the first pixel's centre
    add         s7, s7, t2
    add         s8, s8, t4
    // The place and the rays' green at the row's first pixel, and their steps.
    lw          s0, DB_iu(t6)
    lw          t0, DB_iuR(t6)
    lw          s3, DB_iuK(t6)
    lw          t1, DB_iuKR(t6)
    lw          s1, DB_iv(t6)
    lw          t2, DB_ivR(t6)
    lw          s4, DB_ivK(t6)
    lw          t3, DB_ivKR(t6)
    mul         t0, t0, ra
    mul         t1, t1, ra
    mul         t2, t2, ra
    mul         t3, t3, ra
    add         s0, s0, t0
    add         s3, s3, t1
    add         s1, s1, t2
    add         s4, s4, t3
    lw          s2, DB_y(t6)
    lw          t0, DB_yR(t6)
    lw          s5, DB_yK(t6)
    lw          t1, DB_yKR(t6)
    mul         t0, t0, ra
    mul         t1, t1, ra
    add         s2, s2, t0
    add         s5, s5, t1
    // The row's first pixel and its dither.
    lw          t0, DA_stride(a0)
    lw          a4, DB_px(t6)
    mul         t0, t0, ra
    slli        t1, ra, 4
    slli        t0, t0, 1
    add         a5, a0, t1
    add         a4, a4, t0
    addi        a5, a5, DA_th
    DPIX        0, \swap, 0
    DPIX        1, \swap, 0
    DPIX        2, \swap, 0
    DPIX        3, \swap, 1
    lw          t0, DS_REND(sp)
    addi        ra, ra, 1
    lw          t6, DS_BLK(sp)
    blt         ra, t0, .Ldr\@
    lw          t0, DS_LEFT(sp)
    addi        t6, t6, DB_SIZE
    addi        t0, t0, -1
    sw          t6, DS_BLK(sp)
    sw          t0, DS_LEFT(sp)
    bnez        t0, .Ldb\@
.endm

    .text
    .align  2
    .global globe_detail_asm
    .type   globe_detail_asm, @function
globe_detail_asm:
    lw      t0, DA_n(a0)
    lw      t1, DA_rows(a0)
    blez    t0, .Ldret
    blez    t1, .Ldret
    addi    sp, sp, -DS_SIZE
    sw      ra, DS_RA(sp)
    sw      s0, DS_S+0(sp)
    sw      s1, DS_S+4(sp)
    sw      s2, DS_S+8(sp)
    sw      s3, DS_S+12(sp)
    sw      s4, DS_S+16(sp)
    sw      s5, DS_S+20(sp)
    sw      s6, DS_S+24(sp)
    sw      s7, DS_S+28(sp)
    sw      s8, DS_S+32(sp)
    sw      s9, DS_S+36(sp)
    sw      s10, DS_S+40(sp)
    sw      s11, DS_S+44(sp)
    lw      t2, DA_blocks(a0)
    lw      t3, DA_r0(a0)
    sw      t2, DS_BLK(sp)
    sw      t0, DS_LEFT(sp)
    add     t3, t3, t1
    sw      t3, DS_REND(sp)
    lw      a2, DA_rowBytes(a0)
    li      a6, 0xF800
    lw      t0, DA_swap(a0)
    bnez    t0, .Ldswap
    DBLOCKS 0
    j       .Ldend
.Ldswap:
    DBLOCKS 1
.Ldend:
    lw      ra, DS_RA(sp)
    lw      s0, DS_S+0(sp)
    lw      s1, DS_S+4(sp)
    lw      s2, DS_S+8(sp)
    lw      s3, DS_S+12(sp)
    lw      s4, DS_S+16(sp)
    lw      s5, DS_S+20(sp)
    lw      s6, DS_S+24(sp)
    lw      s7, DS_S+28(sp)
    lw      s8, DS_S+32(sp)
    lw      s9, DS_S+36(sp)
    lw      s10, DS_S+40(sp)
    lw      s11, DS_S+44(sp)
    addi    sp, sp, DS_SIZE
.Ldret:
    ret
    .size   globe_detail_asm, .-globe_detail_asm

#endif
