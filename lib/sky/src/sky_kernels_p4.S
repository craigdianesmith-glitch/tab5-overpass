// The sky dome's drawing loops (sky_kernels.cpp's projectStarsC, projectPointsC, fillColumnsC,
// drawSegmentsC and plotStarsC) for the ESP32-P4. Built for the P4 only, with -DSKY_ASM;
// sky_kernels.cpp calls them through projectStars() and the rest, which keep the C as the
// reference, and sky::useAsm = false sends every call to the C. tools/sky_pie_check runs both
// under qemu and compares them bit for bit: the projected points, and every pixel of whole domes.
//
// Why the bits agree. The projection: sky_kernels.cpp is built with fp-contract off and fuses a
// multiply into an add only where it writes fma_(); each of those is one fmadd.s here, every
// product one fmul.s, in the same order, all in the default rounding mode, and the conversions
// to int (fcvt.w.s, rtz) round towards zero as C's casts do. Only the points' order of
// independent operations differs (two points at a time, so that each one's chain of 3-4 cycle
// FPU results is filled with the other's). The pixels: integer sums the same as the C's, no
// overflow where the C has none, and the same pixels written in the same order wherever the
// order can matter (stars: one after another, each stamp's pixels apart).
//
// PIE (the fill only): 128-bit stores, the address in x8-x15 or x24-x31 (here a5). No hardware
// loops (esp.lp.*): plain addi/bnez. ilp32f: fs0-fs11 and s0-s11 saved where used.

#if defined(__riscv) && defined(SKY_ASM)

// ProjParams
.equ P_c, 36
.equ P_cx, 64
.equ P_cy, 68
// Target
.equ T_base, 0
.equ T_xs, 4
.equ T_ys, 8
.equ T_x0, 12
.equ T_y0, 16
.equ T_x1, 20
.equ T_y1, 24
// StarPaint
.equ S_look, 0
.equ S_colour, 4
.equ S_bg, 8
.equ S_swap, 10

    .text

// =============================================================================================
// Projection. Constants in registers for the whole call:
//   fs0-fs8 the matrix m0-m8; fs9 fs10 fs11 fa5 fa6 fa7 ft11 the polynomial c0-c6;
//   ft10 cx16, ft9 cy16, ft8 zero.
// A point: ft0 x (then g), ft1 y (then X), ft2 z (then Y), ft3 east, ft4 north, ft5 up;
// the second of a pair: ft6, ft7, fa0, fa1, fa2, fa3.
// =============================================================================================
.macro PROJ_ENTER
    addi    sp, sp, -48
    fsw     fs0, 0(sp)
    fsw     fs1, 4(sp)
    fsw     fs2, 8(sp)
    fsw     fs3, 12(sp)
    fsw     fs4, 16(sp)
    fsw     fs5, 20(sp)
    fsw     fs6, 24(sp)
    fsw     fs7, 28(sp)
    fsw     fs8, 32(sp)
    fsw     fs9, 36(sp)
    fsw     fs10, 40(sp)
    fsw     fs11, 44(sp)
    flw     fs0, 0(a0)
    flw     fs1, 4(a0)
    flw     fs2, 8(a0)
    flw     fs3, 12(a0)
    flw     fs4, 16(a0)
    flw     fs5, 20(a0)
    flw     fs6, 24(a0)
    flw     fs7, 28(a0)
    flw     fs8, 32(a0)
    flw     fs9, P_c+0(a0)
    flw     fs10, P_c+4(a0)
    flw     fs11, P_c+8(a0)
    flw     fa5, P_c+12(a0)
    flw     fa6, P_c+16(a0)
    flw     fa7, P_c+20(a0)
    flw     ft11, P_c+24(a0)
    flw     ft10, P_cx(a0)
    flw     ft9, P_cy(a0)
    fmv.w.x ft8, zero
.endm

.macro PROJ_LEAVE
    flw     fs0, 0(sp)
    flw     fs1, 4(sp)
    flw     fs2, 8(sp)
    flw     fs3, 12(sp)
    flw     fs4, 16(sp)
    flw     fs5, 20(sp)
    flw     fs6, 24(sp)
    flw     fs7, 28(sp)
    flw     fs8, 32(sp)
    flw     fs9, 36(sp)
    flw     fs10, 40(sp)
    flw     fs11, 44(sp)
    addi    sp, sp, 48
.endm

// Two points at a1 (8 bytes each), a1 on by 16 and a2 down by 2. Out: X, Y (truncated) in t2, t4
// (the first) and t3, t5 (the second); 0 <= up in t0 and t1; with aux, bytes 6-7 (mag20, bv50)
// in a4 and a5.
.macro PAIR aux
    lh      t0, 0(a1)
    lh      t1, 2(a1)
    lh      t2, 4(a1)
    lh      t3, 8(a1)
    lh      t4, 10(a1)
    lh      t5, 12(a1)
    fcvt.s.w ft0, t0
    fcvt.s.w ft1, t1
    fcvt.s.w ft2, t2
    fcvt.s.w ft6, t3
    fcvt.s.w ft7, t4
    fcvt.s.w fa0, t5
  .if \aux
    lhu     a4, 6(a1)
    lhu     a5, 14(a1)
  .endif
    fmul.s  ft5, fs6, ft0           // up = m6 x
    fmul.s  fa3, fs6, ft6
    fmul.s  ft3, fs0, ft0           // east = m0 x
    fmul.s  fa1, fs0, ft6
    fmul.s  ft4, fs3, ft0           // north = m3 x
    fmul.s  fa2, fs3, ft6
    fmadd.s ft5, fs7, ft1, ft5      // up += m7 y
    fmadd.s fa3, fs7, ft7, fa3
    fmadd.s ft3, fs1, ft1, ft3      // east += m1 y
    fmadd.s fa1, fs1, ft7, fa1
    fmadd.s ft4, fs4, ft1, ft4      // north += m4 y
    fmadd.s fa2, fs4, ft7, fa2
    fmadd.s ft5, fs8, ft2, ft5      // up += m8 z
    fmadd.s fa3, fs8, fa0, fa3
    fmadd.s ft3, fs2, ft2, ft3      // east += m2 z
    fmadd.s fa1, fs2, fa0, fa1
    fmadd.s ft4, fs5, ft2, ft4      // north += m5 z
    fmadd.s fa2, fs5, fa0, fa2
    fmadd.s ft0, ft11, ft5, fa7     // g = c6 up + c5
    fmadd.s ft6, ft11, fa3, fa7
    fle.s   t0, ft8, ft5            // above the horizon (or on it)
    fle.s   t1, ft8, fa3
    fmadd.s ft0, ft0, ft5, fa6      // g = g up + c4
    fmadd.s ft6, ft6, fa3, fa6
    addi    a1, a1, 16
    addi    a2, a2, -2
    fmadd.s ft0, ft0, ft5, fa5      // + c3
    fmadd.s ft6, ft6, fa3, fa5
    fmadd.s ft0, ft0, ft5, fs11     // + c2
    fmadd.s ft6, ft6, fa3, fs11
    fmadd.s ft0, ft0, ft5, fs10     // + c1
    fmadd.s ft6, ft6, fa3, fs10
    fmadd.s ft0, ft0, ft5, fs9      // + c0
    fmadd.s ft6, ft6, fa3, fs9
    fmadd.s ft1, ft0, ft3, ft10     // X = g east + cx
    fmadd.s ft7, ft6, fa1, ft10
    fmadd.s ft2, ft0, ft4, ft9      // Y = g north + cy
    fmadd.s fa0, ft6, fa2, ft9
    fcvt.w.s t2, ft1, rtz
    fcvt.w.s t3, ft7, rtz
    fcvt.w.s t4, ft2, rtz
    fcvt.w.s t5, fa0, rtz
.endm

// One point at a1 (the last of an odd count): X, Y in t2, t4, 0 <= up in t0, aux in a4.
.macro ONE aux
    lh      t0, 0(a1)
    lh      t1, 2(a1)
    lh      t2, 4(a1)
    fcvt.s.w ft0, t0
    fcvt.s.w ft1, t1
    fcvt.s.w ft2, t2
  .if \aux
    lhu     a4, 6(a1)
  .endif
    fmul.s  ft5, fs6, ft0
    fmul.s  ft3, fs0, ft0
    fmul.s  ft4, fs3, ft0
    fmadd.s ft5, fs7, ft1, ft5
    fmadd.s ft3, fs1, ft1, ft3
    fmadd.s ft4, fs4, ft1, ft4
    fmadd.s ft5, fs8, ft2, ft5
    fmadd.s ft3, fs2, ft2, ft3
    fmadd.s ft4, fs5, ft2, ft4
    fmadd.s ft0, ft11, ft5, fa7
    fle.s   t0, ft8, ft5
    fmadd.s ft0, ft0, ft5, fa6
    fmadd.s ft0, ft0, ft5, fa5
    fmadd.s ft0, ft0, ft5, fs11
    fmadd.s ft0, ft0, ft5, fs10
    fmadd.s ft0, ft0, ft5, fs9
    fmadd.s ft1, ft0, ft3, ft10
    fmadd.s ft2, ft0, ft4, ft9
    fcvt.w.s t2, ft1, rtz
    fcvt.w.s t4, ft2, rtz
.endm

// ---------------------------------------------------------------------------------------------
// int sky_project_stars_p4(const ProjParams* p, const StarRecord* s, int n, StarHit* out);
// Every star is stored at out; out moves on 8 bytes only for one above the horizon (no branch:
// the stars come brightest first, up and down at random). Returns how many were kept.
// ---------------------------------------------------------------------------------------------
    .align  2
    .global sky_project_stars_p4
    .type   sky_project_stars_p4, @function
sky_project_stars_p4:
    PROJ_ENTER
    mv      a6, a3                  // where out began
    addi    a7, a2, -1
    blez    a7, 2f                  // fewer than two
1:
    PAIR    1
    sh      t2, 0(a3)
    sh      t4, 2(a3)
    sh      a4, 4(a3)
    slli    t0, t0, 3
    add     a3, a3, t0
    sh      t3, 0(a3)
    sh      t5, 2(a3)
    sh      a5, 4(a3)
    slli    t1, t1, 3
    add     a3, a3, t1
    addi    a7, a2, -1
    bgtz    a7, 1b
2:
    blez    a2, 3f
    ONE     1
    sh      t2, 0(a3)
    sh      t4, 2(a3)
    sh      a4, 4(a3)
    slli    t0, t0, 3
    add     a3, a3, t0
3:
    sub     a0, a3, a6
    srai    a0, a0, 3
    PROJ_LEAVE
    ret
    .size   sky_project_stars_p4, .-sky_project_stars_p4

// ---------------------------------------------------------------------------------------------
// void sky_project_points_p4(const ProjParams* p, const StarRecord* v, int n, uint32_t* xy);
// xy[i] = X | Y << 16, or 0x80008000 below the horizon (a branch: a line's points are above
// or below in long runs).
// ---------------------------------------------------------------------------------------------
    .align  2
    .global sky_project_points_p4
    .type   sky_project_points_p4, @function
sky_project_points_p4:
    PROJ_ENTER
    li      a6, -32768              // 0x8000 in each half
    addi    a7, a2, -1
    blez    a7, 2f
1:
    PAIR    0
    bnez    t0, 4f
    mv      t2, a6
    mv      t4, a6
4:
    sh      t2, 0(a3)
    sh      t4, 2(a3)
    bnez    t1, 5f
    mv      t3, a6
    mv      t5, a6
5:
    sh      t3, 4(a3)
    sh      t5, 6(a3)
    addi    a3, a3, 8
    addi    a7, a2, -1
    bgtz    a7, 1b
2:
    blez    a2, 3f
    ONE     0
    bnez    t0, 6f
    mv      t2, a6
    mv      t4, a6
6:
    sh      t2, 0(a3)
    sh      t4, 2(a3)
3:
    PROJ_LEAVE
    ret
    .size   sky_project_points_p4, .-sky_project_points_p4

// =============================================================================================
// void sky_fill_columns_p4(const Target* t, const Span* spans, uint32_t outside, uint32_t inside);
// yStride is +1 or -1 (the caller checks): each screen column of the clip is a run of memory,
// filled as three runs - outside, the disc, outside - in address order (for -1 the column runs
// upwards in memory, so the outer two swap), each one 2-byte stores up to a 16-byte boundary,
// then 64 bytes a turn, then 16, then 2.
// =============================================================================================

// \n pixels of \c (scalar) / \q (vector) from a5 on; a5 left after them. t1 scratch.
.macro FILLRUN q, c, n
    blez    \n, .Ldone\@
.Lhead\@:
    andi    t1, a5, 15
    beqz    t1, .Lbody\@
    sh      \c, 0(a5)
    addi    a5, a5, 2
    addi    \n, \n, -1
    bnez    \n, .Lhead\@
    j       .Ldone\@
.Lbody\@:
    srli    t1, \n, 5
    beqz    t1, .Leight\@
.Lline\@:
    esp.vst.128.ip \q, a5, 16
    esp.vst.128.ip \q, a5, 16
    esp.vst.128.ip \q, a5, 16
    esp.vst.128.ip \q, a5, 16
    addi    t1, t1, -1
    bnez    t1, .Lline\@
.Leight\@:
    andi    \n, \n, 31
    srli    t1, \n, 3
    beqz    t1, .Ltail\@
.Loct\@:
    esp.vst.128.ip \q, a5, 16
    addi    t1, t1, -1
    bnez    t1, .Loct\@
.Ltail\@:
    andi    \n, \n, 7
    beqz    \n, .Ldone\@
.Lt\@:
    sh      \c, 0(a5)
    addi    a5, a5, 2
    addi    \n, \n, -1
    bnez    \n, .Lt\@
.Ldone\@:
.endm

    .align  2
    .global sky_fill_columns_p4
    .type   sky_fill_columns_p4, @function
sky_fill_columns_p4:
    lw      a4, T_x0(a0)
    lw      a5, T_x1(a0)
    lw      t5, T_y0(a0)
    lw      t6, T_y1(a0)
    bge     a4, a5, 9f              // no columns
    bge     t5, t6, 9f              // no rows
    lw      a6, T_base(a0)
    lw      t0, T_xs(a0)
    lw      a7, T_ys(a0)
    addi    sp, sp, -16             // the two colours in every lane of q0 and q1
    sh      a2, 0(sp)
    sh      a3, 2(sp)
    mv      t3, sp
    esp.vldbc.16.ip q0, t3, 2
    esp.vldbc.16.ip q1, t3, 0
    addi    sp, sp, 16
    sub     a0, a5, a4              // columns
    // Column x0's run: base + 2 (x0 xStride + y0) going down the screen in memory (yStride 1),
    // base + 2 (x0 xStride - (y1 - 1)) going up (yStride -1).
    mul     t1, a4, t0
    bltz    a7, 1f
    add     t1, t1, t5
    j       2f
1:
    sub     t1, t1, t6
    addi    t1, t1, 1
2:
    slli    t1, t1, 1
    add     a6, a6, t1
    slli    t0, t0, 1               // a column on, in bytes
.Lcol:
    lh      t1, 0(a1)               // lo
    lh      t2, 2(a1)               // end
    addi    a1, a1, 4
    bge     t1, t5, 3f              // lo into [y0, y1]
    mv      t1, t5
3:
    ble     t1, t6, 3f
    mv      t1, t6
3:
    bge     t2, t1, 3f              // end into [lo, y1]
    mv      t2, t1
3:
    ble     t2, t6, 3f
    mv      t2, t6
3:
    sub     a4, t1, t5              // above the disc
    sub     t3, t2, t1              // the disc
    sub     t4, t6, t2              // below
    bgez    a7, 4f
    mv      t1, a4
    mv      a4, t4
    mv      t4, t1
4:
    mv      a5, a6
    FILLRUN q0, a2, a4
    FILLRUN q1, a3, t3
    FILLRUN q0, a2, t4
    add     a6, a6, t0
    addi    a0, a0, -1
    bnez    a0, .Lcol
9:
    ret
    .size   sky_fill_columns_p4, .-sky_fill_columns_p4

// =============================================================================================
// void sky_draw_segments_p4(const Target* t, const Segment* s, int n, uint32_t colour);
// drawSegmentsC: the two end pixels, then the run between them cut to the clip first (along x:
// the columns inside [x0, x1), the accumulator moved on to the first by one multiply - the same
// value the C's adds reach), each pixel's other coordinate checked against the clip.
//   a0 base, a1 s, a2 n, a3 colour, a4 xStride * 2, a5 yStride * 2, a6 x0, a7 y0, s0 w, s1 h;
//   t0-t3 the end points (1/16 px), t4 dx, t5 dy, t6 the run's fixed coordinate;
//   s2 s3 scratch, s4 unused, s5 the accumulator, s6 the step, s7 the run's start, s8 its count.
// =============================================================================================

// The pixel (\rx, \ry) if it is inside the clip. s2, s3 scratch.
.macro PUT rx, ry
    sub     s2, \rx, a6
    bgeu    s2, s0, .Lp\@
    sub     s3, \ry, a7
    bgeu    s3, s1, .Lp\@
    mul     s2, \rx, a4
    mul     s3, \ry, a5
    add     s2, s2, s3
    add     s2, s2, a0
    sh      a3, 0(s2)
.Lp\@:
.endm

    .align  2
    .global sky_draw_segments_p4
    .type   sky_draw_segments_p4, @function
sky_draw_segments_p4:
    blez    a2, 8f
    lw      t0, T_x0(a0)
    lw      t1, T_y0(a0)
    lw      t2, T_x1(a0)
    lw      t3, T_y1(a0)
    bge     t0, t2, 8f
    bge     t1, t3, 8f
    addi    sp, sp, -48
    sw      s0, 0(sp)
    sw      s1, 4(sp)
    sw      s2, 8(sp)
    sw      s3, 12(sp)
    sw      s5, 16(sp)
    sw      s6, 20(sp)
    sw      s7, 24(sp)
    sw      s8, 28(sp)
    sub     s0, t2, t0              // w
    sub     s1, t3, t1              // h
    mv      a6, t0
    mv      a7, t1
    lw      a4, T_xs(a0)
    slli    a4, a4, 1
    lw      a5, T_ys(a0)
    slli    a5, a5, 1
    lw      a0, T_base(a0)
.Lseg:
    lh      t0, 0(a1)
    lh      t1, 2(a1)
    lh      t2, 4(a1)
    lh      t3, 6(a1)
    addi    a1, a1, 8
    sub     t4, t2, t0              // dx
    sub     t5, t3, t1              // dy
    srai    t6, t4, 31
    xor     s2, t4, t6
    sub     s2, s2, t6              // |dx|
    srai    t6, t5, 31
    xor     s3, t5, t6
    sub     s3, s3, t6              // |dy|
    blt     s2, s3, .Ly
    // ---- along x ----
    bgez    t4, 1f
    mv      t6, t0
    mv      t0, t2
    mv      t2, t6
    mv      t6, t1
    mv      t1, t3
    mv      t3, t6
    neg     t4, t4
    neg     t5, t5
1:
    srai    s7, t0, 4               // i0
    srai    t6, t1, 4               // j0
    PUT     s7, t6
    srai    t2, t2, 4               // i1
    srai    t3, t3, 4
    PUT     t2, t3
    sub     s8, t2, s7
    addi    s8, s8, -2
    bltz    s8, .Lnext              // no columns between
    slli    s6, t5, 16
    div     s6, s6, t4              // slope = dy * 65536 / dx
    andi    s5, t1, 15
    slli    s5, s5, 16
    slli    s2, s7, 4
    addi    s2, s2, 24              // (i0 + 1) * 16 + 8
    sub     s2, s2, t0
    mul     s2, s2, s6
    add     s5, s5, s2              // acc at column i0 + 1
    slli    s6, s6, 4               // step = slope * 16
    addi    s7, s7, 1               // first column
    addi    t2, t2, -1              // last
    bge     s7, a6, 2f              // the first inside the clip, the accumulator with it
    sub     s2, a6, s7
    mul     s2, s2, s6
    add     s5, s5, s2
    mv      s7, a6
2:
    add     s2, a6, s0
    addi    s2, s2, -1              // x1 - 1
    ble     t2, s2, 3f
    mv      t2, s2
3:
    sub     s8, t2, s7
    bltz    s8, .Lnext
    addi    s8, s8, 1               // columns
    mul     t2, s7, a4
    add     t2, t2, a0              // the first column's address at row 0
.Lxl:
    srai    s2, s5, 20
    add     s2, s2, t6              // its row
    sub     s3, s2, a7
    bgeu    s3, s1, 4f
    mul     s3, s2, a5
    add     s3, s3, t2
    sh      a3, 0(s3)
4:
    add     t2, t2, a4
    add     s5, s5, s6
    addi    s8, s8, -1
    bnez    s8, .Lxl
    j       .Lnext
    // ---- along y ----
.Ly:
    bgez    t5, 1f
    mv      t6, t0
    mv      t0, t2
    mv      t2, t6
    mv      t6, t1
    mv      t1, t3
    mv      t3, t6
    neg     t4, t4
    neg     t5, t5
1:
    srai    s7, t1, 4               // j0
    srai    t6, t0, 4               // i0
    PUT     t6, s7
    srai    t2, t2, 4
    srai    t3, t3, 4               // j1
    PUT     t2, t3
    sub     s8, t3, s7
    addi    s8, s8, -2
    bltz    s8, .Lnext
    slli    s6, t4, 16
    div     s6, s6, t5              // slope = dx * 65536 / dy
    andi    s5, t0, 15
    slli    s5, s5, 16
    slli    s2, s7, 4
    addi    s2, s2, 24
    sub     s2, s2, t1
    mul     s2, s2, s6
    add     s5, s5, s2
    slli    s6, s6, 4
    addi    s7, s7, 1               // first row
    addi    t3, t3, -1              // last
    bge     s7, a7, 2f
    sub     s2, a7, s7
    mul     s2, s2, s6
    add     s5, s5, s2
    mv      s7, a7
2:
    add     s2, a7, s1
    addi    s2, s2, -1              // y1 - 1
    ble     t3, s2, 3f
    mv      t3, s2
3:
    sub     s8, t3, s7
    bltz    s8, .Lnext
    addi    s8, s8, 1
    mul     t3, s7, a5
    add     t3, t3, a0              // the first row's address at column 0
.Lyl:
    srai    s2, s5, 20
    add     s2, s2, t6              // its column
    sub     s3, s2, a6
    bgeu    s3, s0, 4f
    mul     s3, s2, a4
    add     s3, s3, t3
    sh      a3, 0(s3)
4:
    add     t3, t3, a5
    add     s5, s5, s6
    addi    s8, s8, -1
    bnez    s8, .Lyl
.Lnext:
    addi    a2, a2, -1
    bnez    a2, .Lseg
    lw      s0, 0(sp)
    lw      s1, 4(sp)
    lw      s2, 8(sp)
    lw      s3, 12(sp)
    lw      s5, 16(sp)
    lw      s6, 20(sp)
    lw      s7, 24(sp)
    lw      s8, 28(sp)
    addi    sp, sp, 48
8:
    ret
    .size   sky_draw_segments_p4, .-sky_draw_segments_p4

// =============================================================================================
// void sky_plot_stars_p4(const Target* t, const StarHit* s, int n, const StarPaint* p);
// plotStarsC, a star at a time: its look (stamp, weight) and colour from the tables, its centre's
// address, then a pixel, a cross or a disc, each pixel checked against the clip.
//   a0 base, a1 s, a2 n, a3 look, a4 colours, a5 xStride * 2, a6 yStride * 2, a7 x0, t5 y0,
//   t6 w, s0 h, s8 x1 - 1, s1 the sky's colour spread (0x07E0F81F lanes), s2 that mask,
//   s3 swap, s4 the disc table; per star t0 x, t1 y, t2 look, t3 colour, t4 the centre's address.
// =============================================================================================

// \rd = blend565(bg, \rc, \rw): spread, (s - d) * w >> 5 + d, masked, folded (bits 16 up are
// left over: only the low 16 are stored). s9 scratch.
.macro BLEND rd, rc, rw
    slli    \rd, \rc, 16
    or      \rd, \rd, \rc
    and     \rd, \rd, s2
    sub     \rd, \rd, s1
    mul     \rd, \rd, \rw
    srli    \rd, \rd, 5
    add     \rd, \rd, s1
    and     \rd, \rd, s2
    srli    s9, \rd, 16
    or      \rd, \rd, s9
.endm

// With swap set, \r's low 16 bits byte for byte the other way round. s9 scratch.
.macro SWAP16 r
    beqz    s3, .Lns\@
    srli    s9, \r, 8
    andi    s9, s9, 0xff
    andi    \r, \r, 0xff
    slli    \r, \r, 8
    or      \r, \r, s9
.Lns\@:
.endm

// \rc at \ra, the pixel (\rx, \ry), if that is inside the clip. s5 scratch.
.macro PUTAT rx, ry, ra, rc
    sub     s5, \rx, a7
    bgeu    s5, t6, .Lq\@
    sub     s5, \ry, t5
    bgeu    s5, s0, .Lq\@
    sh      \rc, 0(\ra)
.Lq\@:
.endm

    .align  2
    .global sky_plot_stars_p4
    .type   sky_plot_stars_p4, @function
sky_plot_stars_p4:
    blez    a2, 9f
    lw      t0, T_x0(a0)
    lw      t1, T_y0(a0)
    lw      t2, T_x1(a0)
    lw      t3, T_y1(a0)
    bge     t0, t2, 9f
    bge     t1, t3, 9f
    addi    sp, sp, -48
    sw      s0, 0(sp)
    sw      s1, 4(sp)
    sw      s2, 8(sp)
    sw      s3, 12(sp)
    sw      s4, 16(sp)
    sw      s5, 20(sp)
    sw      s6, 24(sp)
    sw      s7, 28(sp)
    sw      s8, 32(sp)
    sw      s9, 36(sp)
    sw      s10, 40(sp)
    sw      s11, 44(sp)
    mv      a7, t0                  // x0
    mv      t5, t1                  // y0
    sub     t6, t2, t0              // w
    sub     s0, t3, t1              // h
    addi    s8, t2, -1              // x1 - 1
    lw      a5, T_xs(a0)
    slli    a5, a5, 1
    lw      a6, T_ys(a0)
    slli    a6, a6, 1
    lw      a0, T_base(a0)
    lw      a4, S_colour(a3)
    lhu     s1, S_bg(a3)
    lhu     s3, S_swap(a3)
    lw      a3, S_look(a3)
    li      s2, 0x07E0F81F
    slli    t0, s1, 16
    or      s1, s1, t0
    and     s1, s1, s2
    la      s4, sky_disc_hw
.Lstar:
    lh      t0, 0(a1)
    lh      t1, 2(a1)
    lb      t2, 4(a1)               // mag20
    lb      t3, 5(a1)               // bv50
    addi    a1, a1, 8
    srai    t0, t0, 4               // the pixel
    srai    t1, t1, 4
    addi    t2, t2, 128
    slli    t2, t2, 1
    add     t2, t2, a3
    lhu     t2, 0(t2)               // look
    addi    t3, t3, 128
    slli    t3, t3, 1
    add     t3, t3, a4
    lhu     t3, 0(t3)               // colour
    mul     t4, t0, a5
    mul     s5, t1, a6
    add     t4, t4, s5
    add     t4, t4, a0              // the centre's address
    andi    s5, t2, 0xff            // the stamp
    beqz    s5, .Lpixel
    addi    s6, s5, -1
    beqz    s6, .Lcross
    // ---- a disc of radius r (s5, 4 at most): row dy from -r to r, half width kDiscHW[r][|dy|] ----
    li      s6, 4
    ble     s5, s6, 1f
    mv      s5, s6
1:
    slli    s6, s5, 2
    add     s6, s6, s5
    add     s6, s6, s4              // the table's row for r
    mv      s7, t3
    SWAP16  s7
    neg     s9, s5                  // dy
.Ldy:
    srai    s11, s9, 31
    xor     s10, s9, s11
    sub     s10, s10, s11
    add     s10, s10, s6
    lbu     s10, 0(s10)             // hw
    add     s11, t1, s9
    sub     s11, s11, t5
    bgeu    s11, s0, .Lrow          // the row outside the clip
    mul     s11, s9, a6
    add     s11, s11, t4            // (x, y + dy)
    sub     t3, a7, t0              // x0 - x
    neg     t2, s10                 // -hw
    bge     t2, t3, 2f
    mv      t2, t3                  // dxa = max(-hw, x0 - x)
2:
    sub     t3, s8, t0              // x1 - 1 - x
    bge     s10, t3, 3f
    mv      t3, s10                 // dxb = min(hw, x1 - 1 - x)
3:
    sub     t3, t3, t2              // pixels - 1
    bltz    t3, .Lrow
    mul     s10, t2, a5
    add     s10, s10, s11
.Ldx:
    sh      s7, 0(s10)
    add     s10, s10, a5
    addi    t3, t3, -1
    bgez    t3, .Ldx
.Lrow:
    addi    s9, s9, 1
    ble     s9, s5, .Ldy
    j       .Lstarnext
    // ---- a cross: the colour in the middle, half way to the sky round it ----
.Lcross:
    li      s10, 16
    BLEND   s11, t3, s10
    mv      s7, t3
    SWAP16  s11
    SWAP16  s7
    addi    s9, t1, -1
    sub     s10, t4, a6
    PUTAT   t0, s9, s10, s11        // (x, y - 1)
    addi    s9, t0, -1
    sub     s10, t4, a5
    PUTAT   s9, t1, s10, s11        // (x - 1, y)
    PUTAT   t0, t1, t4, s7          // (x, y)
    addi    s9, t0, 1
    add     s10, t4, a5
    PUTAT   s9, t1, s10, s11        // (x + 1, y)
    addi    s9, t1, 1
    add     s10, t4, a6
    PUTAT   t0, s9, s10, s11        // (x, y + 1)
    j       .Lstarnext
    // ---- a pixel, its colour mixed into the sky's by its weight ----
.Lpixel:
    srli    s6, t2, 8
    BLEND   s7, t3, s6
    SWAP16  s7
    PUTAT   t0, t1, t4, s7
.Lstarnext:
    addi    a2, a2, -1
    bnez    a2, .Lstar
    lw      s0, 0(sp)
    lw      s1, 4(sp)
    lw      s2, 8(sp)
    lw      s3, 12(sp)
    lw      s4, 16(sp)
    lw      s5, 20(sp)
    lw      s6, 24(sp)
    lw      s7, 28(sp)
    lw      s8, 32(sp)
    lw      s9, 36(sp)
    lw      s10, 40(sp)
    lw      s11, 44(sp)
    addi    sp, sp, 48
9:
    ret
    .size   sky_plot_stars_p4, .-sky_plot_stars_p4

    .section .rodata
    // sky_kernels.cpp's kDiscHW: per radius 0-4, the half width of row |dy| = 0..4.
sky_disc_hw:
    .byte   0, 0, 0, 0, 0
    .byte   1, 1, 0, 0, 0
    .byte   2, 2, 1, 0, 0
    .byte   3, 3, 2, 1, 0
    .byte   4, 4, 4, 3, 2

#endif
