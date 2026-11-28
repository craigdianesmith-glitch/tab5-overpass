// The globe's ray shading (globe_kernels.cpp, shadeK; with the Earth texture, shadeTexK), and at
// the end its lines' pixels (lineSpanC), in scalar floating point for the ESP32-P4. The shading:
// the same operations in the same order, two rays at a time so that each one's chain of 3-4 cycle
// FPU results is filled with the other's work. Built for the P4 only, with -DGLOBE_PIE; globe_kernels.cpp
// calls these through shadeSpan() and lineSpan(), which keep the C (shadeSpanC, lineSpanC) as
// the reference. tools/globe_pie_check compares the two bit for bit under qemu.
//
// Why the bits agree: globe_kernels.cpp is built with fp-contract off, and fuses a multiply
// into an add only where it writes fma_(); each fma_ is one fmadd/fmsub/fnmsub here (a negated
// operand is exact), every other operation the instruction of the same name, all in the
// default rounding mode, and the conversions to int round towards zero as C's do. sqrt and
// the divide are the single correctly rounded instructions on both sides; no library call is
// involved. The few places where this code takes another road to the same value:
//   - The land's night and day colours come from ShadeK's tables at no land (L = 0) and all
//     land (cov = 65536), which makeK() builds with the shading's own fma; only coastal rays
//     (some of a block's four cells land) compute them. fma(dN, 0, nO) is nO exactly.
//   - The land lookup is done every ray (the C skips it when landScale is 0, where L is 0
//     either way: the tables are then the ocean's) and its "no land under any of the four
//     cells" early out is the ocean table.
//   - A pair with one ray on the Earth and one off it shades both as the first (the Earth),
//     then overwrites the other's output with its glow, worked out beforehand.
//   - The lines' (globe_line_fpu, its pipelined way): listed where it begins.
//
// ilp32f: fs0-fs11 and s0-s11 are saved and restored; ra is saved and used as a flag.
// No hardware loops; no PIE.

#if defined(__riscv) && defined(GLOBE_PIE)

// ShadeK (globe_kernels.cpp, which static_asserts the same offsets).
.equ K_u0, 0
.equ K_du, 4
.equ K_eA, 8
.equ K_eR, 12
.equ K_eF, 16
.equ K_lv, 20
.equ K_K1, 24
.equ K_one, 28
.equ K_A, 32
.equ K_R, 44
.equ K_F, 56
.equ K_E, 68
.equ K_sun, 80
.equ K_sat, 92
.equ K_cosFoot, 104
.equ K_landK, 108
.equ K_landOff, 112
.equ K_landHi, 116
.equ K_landScale, 120
.equ K_invTw, 124
.equ K_twO, 128
.equ K_three, 132
.equ K_mtwo, 136
.equ K_c02, 140
.equ K_c08, 144
.equ K_s2, 148
.equ K_o2, 152
.equ K_c078, 156
.equ K_c022, 160
.equ K_c03, 164
.equ K_half, 168
.equ K_c107, 172
.equ K_maxRB, 176
.equ K_maxG, 180
.equ K_nO, 184
.equ K_dN, 196
.equ K_dO, 208
.equ K_dD, 220
.equ K_atm, 232
.equ K_foot, 244
.equ K_space, 256
.equ K_invGlow, 268
.equ K_c075, 272
.equ K_c082, 276
.equ K_c018, 280
.equ K_tab0, 284
.equ K_tab1, 308
.equ K_spaceOut, 332
.equ K_mask, 344

// The stack: two coastal colour tables (nc r g b, dc r g b), then the saved registers.
.equ ST_TAB0, 0
.equ ST_TAB1, 24
.equ ST_RA, 48
.equ ST_S, 52        // s0-s11
.equ ST_FS, 100      // fs0-fs11
.equ ST_SIZE, 160

// Registers kept through the loop:
//   fs0 1.0   fs1 0.0   fs2 the pair's first ray index (float)   fs3-fs9 u0 du eA eR eF lv K1
//   a0 K   a1 pairs left   a2 a3 a4 the outputs (r, g, b)
//   s0 s1 s2 the land mask's x, y and z faces (positive; the negative face is 8 KB on)
//   ra 0, or which ray of a mixed pair (1 or 2) has its glow waiting in s9 s10 s11
// Each ray's geometry: e (E.d), D (the discriminant), inv (1 / |d|^2), d (3):
//   ray 0 in ft0-ft5, ray 1 in ft6-ft11. fa0-fa7, fs10, fs11 and t0-t5 are scratch.

// A Hermite smoothstep's tail: dst = t^2 (3 - 2t) with t = clamp01(dst); tmp scratch,
// fa2 = -2 and fa3 = 3.
.macro HERMITE dst, tmp
    fmax.s      \dst, \dst, fs1
    fmin.s      \dst, \dst, fs0
    fmadd.s     \tmp, fa2, \dst, fa3
    fmul.s      \dst, \dst, \dst
    fmul.s      \dst, \dst, \tmp
.endm

// One ray off the Earth (the C's else branch): its colour as three ints in oR oG oB. Uses its
// own geometry registers, fa0-fa5 and t0 only.
.macro GLOW e, D, inv, dx, dy, dz, oR, oG, oB
    flt.s       t0, \e, fs1
    beqz        t0, .Lsp\@                  // e >= 0: space
    fmul.s      fa0, \D, \inv
    flw         fa1, K_invGlow(a0)
    fmadd.s     fa0, fa0, fa1, fs0          // gl0 = (D inv) invGlow + 1
    flt.s       t0, fs1, fa0
    beqz        t0, .Lsp\@                  // !(gl0 > 0): space
    fmin.s      fa0, fa0, fs0               // gl
    flw         fa1, K_c075(a0)
    fmul.s      fa2, \e, \inv               // s
    fmul.s      fa1, fa1, fa0               // 0.75 gl
    fmul.s      fa0, fa0, fa0               // gl^2
    flw         fa3, K_E(a0)
    flw         fa4, K_E+4(a0)
    flw         fa5, K_E+8(a0)
    fnmsub.s    \dx, \dx, fa2, fa3          // Pc = E - d s
    fnmsub.s    \dy, \dy, fa2, fa4
    fnmsub.s    \dz, \dz, fa2, fa5
    fmul.s      fa0, fa1, fa0               // G
    flw         fa3, K_sun(a0)
    flw         fa4, K_sun+4(a0)
    flw         fa5, K_sun+8(a0)
    fmul.s      fa1, \dx, fa3
    fmadd.s     fa1, \dy, fa4, fa1
    flw         fa3, K_s2(a0)
    flw         fa4, K_o2(a0)
    fmadd.s     fa1, \dz, fa5, fa1          // sd
    flw         fa2, K_mtwo(a0)
    fmadd.s     fa1, fa1, fa3, fa4          // sd s2 + o2
    flw         fa3, K_three(a0)
    HERMITE     fa1, fa4
    flw         fa2, K_c082(a0)
    flw         fa3, K_c018(a0)
    fmadd.s     fa1, fa2, fa1, fa3
    fmul.s      fa1, fa1, fa0               // lit
    fsub.s      fa0, fs0, fa0               // keep = 1 - G
    flw         fa2, K_space(a0)
    flw         fa3, K_space+4(a0)
    flw         fa4, K_space+8(a0)
    fmul.s      fa2, fa2, fa0
    fmul.s      fa3, fa3, fa0
    fmul.s      fa4, fa4, fa0
    flw         fa5, K_atm(a0)
    fmadd.s     fa2, fa5, fa1, fa2
    flw         fa5, K_atm+4(a0)
    fmadd.s     fa3, fa5, fa1, fa3
    flw         fa5, K_atm+8(a0)
    fmadd.s     fa4, fa5, fa1, fa4
    flw         fa5, K_maxRB(a0)
    flw         fa0, K_maxG(a0)
    fmin.s      fa2, fa2, fa5
    fmin.s      fa3, fa3, fa0
    fmin.s      fa4, fa4, fa5
    fcvt.w.s    \oR, fa2, rtz
    fcvt.w.s    \oG, fa3, rtz
    fcvt.w.s    \oB, fa4, rtz
    j           .Lgd\@
.Lsp\@:
    lw          \oR, K_spaceOut(a0)
    lw          \oG, K_spaceOut+4(a0)
    lw          \oB, K_spaceOut+8(a0)
.Lgd\@:
.endm

// The land mask's face and cell under P (landCoverage's float half): iu, iv the position on
// the face (8 bits of fraction, clamped), fb the face's first word. ax ay az are |P|, k the
// scale (kLandK / max|P|); fu fv scratch (may be ax ay). fs11 kLandOff, fs10 kLandHi.
.macro FACE px, py, pz, ax, ay, az, k, fu, fv, iu, iv, fb
    fle.s       t0, \ay, \ax
    fle.s       t1, \az, \ax
    and         t0, t0, t1
    bnez        t0, .Lfx\@                  // ax >= ay && ax >= az
    fle.s       t0, \az, \ay
    bnez        t0, .Lfy\@                  // ay >= az
    fle.s       t0, fs1, \pz                // z: a = x, b = y
    fmadd.s     \fu, \px, \k, fs11
    fmadd.s     \fv, \py, \k, fs11
    mv          t1, s2
    j           .Lfj\@
.Lfx\@:
    fle.s       t0, fs1, \px                // x: a = y, b = z
    fmadd.s     \fu, \py, \k, fs11
    fmadd.s     \fv, \pz, \k, fs11
    mv          t1, s0
    j           .Lfj\@
.Lfy\@:
    fle.s       t0, fs1, \py                // y: a = x, b = z
    fmadd.s     \fu, \px, \k, fs11
    fmadd.s     \fv, \pz, \k, fs11
    mv          t1, s1
.Lfj\@:
    xori        t0, t0, 1                   // !(P >= 0): the negative face
    fmax.s      \fu, \fu, fs1
    fmax.s      \fv, \fv, fs1
    slli        t0, t0, 13
    fmin.s      \fu, \fu, fs10
    fmin.s      \fv, \fv, fs10
    add         \fb, t1, t0
    fcvt.w.s    \iu, \fu, rtz
    fcvt.w.s    \iv, \fv, rtz
.endm

// A ray's land (landCoverage's integer half) from its two shifted mask words w0 w1 (bit 0 the
// cell at i0, bit 1 the next, of rows j0 and j0 + 1): tab = its colour table (nc, dc).
// tx ty hold iu iv on entry. tmp is scratch, as are fa0-fa2; stoff the stack table.
.macro LAND w0, w1, tx, ty, tab, tmp, stoff
    or          \tmp, \w0, \w1
    andi        \tmp, \tmp, 3
    beqz        \tmp, .Locean\@
    and         \tmp, \w0, \w1
    andi        \tmp, \tmp, 3
    addi        \tmp, \tmp, -3
    beqz        \tmp, .Lland\@
    // A coast: the bilinear blend of the four cells, then its colours.
    andi        \tx, \tx, 255
    andi        \ty, \ty, 255
    andi        \tmp, \w0, 1                // b00
    srli        \w0, \w0, 1
    andi        \w0, \w0, 1                 // b01
    sub         \w0, \w0, \tmp
    mul         \w0, \w0, \tx
    slli        \tmp, \tmp, 8
    add         \w0, \w0, \tmp              // top
    andi        \tmp, \w1, 1                // b10
    srli        \w1, \w1, 1
    andi        \w1, \w1, 1                 // b11
    sub         \w1, \w1, \tmp
    mul         \w1, \w1, \tx
    slli        \tmp, \tmp, 8
    add         \w1, \w1, \tmp              // bot
    sub         \w1, \w1, \w0
    mul         \w1, \w1, \ty
    slli        \w0, \w0, 8
    add         \w0, \w0, \w1               // cov
    fcvt.s.w    fa0, \w0
    flw         fa1, K_landScale(a0)
    fmul.s      fa0, fa0, fa1               // L
    .irp c, 0, 4, 8
    flw         fa1, K_dN+\c(a0)
    flw         fa2, K_nO+\c(a0)
    fmadd.s     fa1, fa1, fa0, fa2          // night(L)
    fsw         fa1, \stoff+\c(sp)
    flw         fa1, K_dD+\c(a0)
    flw         fa2, K_dO+\c(a0)
    fmadd.s     fa1, fa1, fa0, fa2          // day(L)
    fsw         fa1, \stoff+12+\c(sp)
    .endr
    addi        \tab, sp, \stoff
    j           .Lld\@
.Locean\@:
    addi        \tab, a0, K_tab0
    j           .Lld\@
.Lland\@:
    addi        \tab, a0, K_tab1
.Lld\@:
.endm

// One colour channel of both rays (byte offset c into the tables), clamped to max, stored at
// out. k1 ft2/ft8, bright ft3/ft9, lit ft4/ft10, keep ft0/ft6; fs10 = 1.07; s3 s4 the feet.
.macro CHAN c, max, out
    flw         fa0, \c(s5)                 // night
    flw         fa1, 12+\c(s5)              // day
    flw         fa2, \c(s6)
    flw         fa3, 12+\c(s6)
    flw         fa4, K_atm+\c(a0)
    fmsub.s     fa1, fa1, ft3, fa0          // day bright - night
    fmsub.s     fa3, fa3, ft9, fa2
    flw         fa5, K_foot+\c(a0)
    fmadd.s     fa0, fa1, ft2, fa0          // (.) k1 + night
    fmadd.s     fa2, fa3, ft8, fa2
    fmul.s      fa0, fa0, ft0               // * keep
    fmul.s      fa2, fa2, ft6
    fmadd.s     fa0, fa4, ft4, fa0          // + atm lit
    fmadd.s     fa2, fa4, ft10, fa2
    beqz        s3, 1f
    fmadd.s     fa0, fa0, fs10, fa5         // the footprint: * 1.07 + foot
1:
    beqz        s4, 2f
    fmadd.s     fa2, fa2, fs10, fa5
2:
    fmin.s      fa0, fa0, \max
    fmin.s      fa2, fa2, \max
    fcvt.w.s    t0, fa0, rtz
    fcvt.w.s    t1, fa2, rtz
    sh          t0, 0(\out)
    sh          t1, 2(\out)
.endm

// ---------------------------------------------------------------------------------------------
// void globe_shade_fpu(const ShadeK* K, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0);
//
// shadeK for rays fi0, fi0 + 1, ..., fi0 + 2 pairs - 1, into r[0..], g[0..], b[0..].
// ---------------------------------------------------------------------------------------------
    .text
    .align  2
    .global globe_shade_fpu
    .type   globe_shade_fpu, @function
globe_shade_fpu:
    blez    a1, .Lret
    addi    sp, sp, -ST_SIZE
    sw      ra, ST_RA(sp)
    sw      s0, ST_S+0(sp)
    sw      s1, ST_S+4(sp)
    sw      s2, ST_S+8(sp)
    sw      s3, ST_S+12(sp)
    sw      s4, ST_S+16(sp)
    sw      s5, ST_S+20(sp)
    sw      s6, ST_S+24(sp)
    sw      s7, ST_S+28(sp)
    sw      s8, ST_S+32(sp)
    sw      s9, ST_S+36(sp)
    sw      s10, ST_S+40(sp)
    sw      s11, ST_S+44(sp)
    fsw     fs0, ST_FS+0(sp)
    fsw     fs1, ST_FS+4(sp)
    fsw     fs2, ST_FS+8(sp)
    fsw     fs3, ST_FS+12(sp)
    fsw     fs4, ST_FS+16(sp)
    fsw     fs5, ST_FS+20(sp)
    fsw     fs6, ST_FS+24(sp)
    fsw     fs7, ST_FS+28(sp)
    fsw     fs8, ST_FS+32(sp)
    fsw     fs9, ST_FS+36(sp)
    fsw     fs10, ST_FS+40(sp)
    fsw     fs11, ST_FS+44(sp)
    fmv.s   fs2, fa0
    flw     fs0, K_one(a0)
    fmv.w.x fs1, zero
    flw     fs3, K_u0(a0)
    flw     fs4, K_du(a0)
    flw     fs5, K_eA(a0)
    flw     fs6, K_eR(a0)
    flw     fs7, K_eF(a0)
    flw     fs8, K_lv(a0)
    flw     fs9, K_K1(a0)
    lw      s0, K_mask(a0)
    li      t0, 16384
    add     s1, s0, t0
    add     s2, s1, t0
    li      ra, 0

.Lpair:
    // --- Both rays: d = A + R u - F u^2, e = E.d, D = e^2 - K1 |d|^4, inv = 1 / |d|^2.
    fadd.s      fa0, fs2, fs0               // the second ray's index
    fmadd.s     fa1, fs4, fs2, fs3          // u = du i + u0
    fmadd.s     fa2, fs4, fa0, fs3
    fadd.s      fs2, fa0, fs0               // the next pair's
    fmul.s      fa3, fa1, fa1               // u^2
    fmul.s      fa4, fa2, fa2
    fmadd.s     ft0, fa1, fs6, fs5          // u eR + eA
    fmadd.s     ft6, fa2, fs6, fs5
    fadd.s      fa5, fa3, fs8               // |d| = u^2 + (1 + v^2)
    fadd.s      fa6, fa4, fs8
    fnmsub.s    ft0, fa3, fs7, ft0          // e = - u^2 eF + .
    fnmsub.s    ft6, fa4, fs7, ft6
    fmul.s      fa5, fa5, fa5               // |d|^2
    fmul.s      fa6, fa6, fa6
    fdiv.s      ft2, fs0, fa5               // inv
    fdiv.s      ft8, fs0, fa6
    fmul.s      fa5, fs9, fa5               // K1 |d|^2
    fmul.s      fa6, fs9, fa6
    flw         fa7, K_A(a0)
    flw         fs10, K_R(a0)
    flw         fs11, K_F(a0)
    fmsub.s     ft1, ft0, ft0, fa5          // D
    fmsub.s     ft7, ft6, ft6, fa6
    fmadd.s     ft3, fs10, fa1, fa7         // dx = - F u^2 + (R u + A)
    fmadd.s     ft9, fs10, fa2, fa7
    flw         fa7, K_A+4(a0)
    flw         fs10, K_R+4(a0)
    fnmsub.s    ft3, fs11, fa3, ft3
    fnmsub.s    ft9, fs11, fa4, ft9
    flw         fs11, K_F+4(a0)
    fmadd.s     ft4, fs10, fa1, fa7         // dy
    fmadd.s     ft10, fs10, fa2, fa7
    flw         fa7, K_A+8(a0)
    flw         fs10, K_R+8(a0)
    fnmsub.s    ft4, fs11, fa3, ft4
    fnmsub.s    ft10, fs11, fa4, ft10
    flw         fs11, K_F+8(a0)
    fmadd.s     ft5, fs10, fa1, fa7         // dz
    fmadd.s     ft11, fs10, fa2, fa7
    fle.s       t0, fs1, ft1                // D >= 0
    flt.s       t1, ft0, fs1                // e < 0
    fnmsub.s    ft5, fs11, fa3, ft5
    fnmsub.s    ft11, fs11, fa4, ft11
    and         t0, t0, t1                  // ray 0 on the Earth
    fle.s       t2, fs1, ft7
    flt.s       t1, ft6, fs1
    and         t2, t2, t1                  // ray 1
    and         t1, t0, t2
    beqz        t1, .Lnotboth

.Learth:
    // --- Both on the Earth. The distance, the surface point P = E - d tn, the limb's edge.
    fsqrt.s     fa0, ft1
    fsqrt.s     fa1, ft7
    flw         fa2, K_E(a0)
    flw         fa3, K_E+4(a0)
    flw         fa4, K_E+8(a0)
    fnmsub.s    ft1, ft1, ft2, fs0          // edge = 1 - D inv
    fnmsub.s    ft7, ft7, ft8, fs0
    fadd.s      fa0, ft0, fa0               // e + sqrt D
    fadd.s      fa1, ft6, fa1
    fmul.s      fa0, fa0, ft2               // tn
    fmul.s      fa1, fa1, ft8
    fnmsub.s    ft3, ft3, fa0, fa2          // P
    fnmsub.s    ft9, ft9, fa1, fa2
    fnmsub.s    ft4, ft4, fa0, fa3
    fnmsub.s    ft10, ft10, fa1, fa3
    fnmsub.s    ft5, ft5, fa0, fa4
    fnmsub.s    ft11, ft11, fa1, fa4
    // The land's face scale kLandK / max|P| (its divide runs under the dot products).
    fsgnjx.s    fa0, ft3, ft3
    fsgnjx.s    fa3, ft9, ft9
    fsgnjx.s    fa1, ft4, ft4
    fsgnjx.s    fa4, ft10, ft10
    fsgnjx.s    fa2, ft5, ft5
    fsgnjx.s    fa5, ft11, ft11
    fmax.s      ft2, fa0, fa1
    fmax.s      ft8, fa3, fa4
    flw         fs10, K_landK(a0)
    fmax.s      ft2, ft2, fa2
    fmax.s      ft8, ft8, fa5
    fdiv.s      ft2, fs10, ft2              // k
    fdiv.s      ft8, fs10, ft8
    // sd = P.sun; the footprint: P.sat > cosFoot.
    flw         fa6, K_sun(a0)
    flw         fa7, K_sun+4(a0)
    flw         fs10, K_sun+8(a0)
    fmul.s      ft0, ft3, fa6
    fmul.s      ft6, ft9, fa6
    flw         fa6, K_sat(a0)
    fmadd.s     ft0, ft4, fa7, ft0
    fmadd.s     ft6, ft10, fa7, ft6
    flw         fa7, K_sat+4(a0)
    fmadd.s     ft0, ft5, fs10, ft0         // sd
    fmadd.s     ft6, ft11, fs10, ft6
    fmul.s      fs10, ft3, fa6
    fmul.s      fs11, ft9, fa6
    flw         fa6, K_sat+8(a0)
    fmadd.s     fs10, ft4, fa7, fs10
    fmadd.s     fs11, ft10, fa7, fs11
    flw         fa7, K_cosFoot(a0)
    fmadd.s     fs10, ft5, fa6, fs10
    fmadd.s     fs11, ft11, fa6, fs11
    flt.s       s3, fa7, fs10
    flt.s       s4, fa7, fs11
    flw         fs11, K_landOff(a0)
    flw         fs10, K_landHi(a0)
    FACE        ft3, ft4, ft5, fa0, fa1, fa2, ft2, fa0, fa1, a5, a6, s7
    FACE        ft9, ft10, ft11, fa3, fa4, fa5, ft8, fa3, fa4, a7, t6, s8
    // The two mask words under each: rows j0 and j0 + 1 (32 bytes on), i0 >> 5 along.
    srli        t0, a5, 13
    srli        t1, a7, 13
    srai        t2, a6, 3
    srai        t3, t6, 3
    slli        t0, t0, 2
    slli        t1, t1, 2
    andi        t2, t2, -32
    andi        t3, t3, -32
    add         t0, t0, s7
    add         t1, t1, s8
    add         t0, t0, t2
    add         t1, t1, t3
    lw          t2, 0(t0)
    lw          t3, 0(t1)
    lw          t4, 32(t0)
    lw          t5, 32(t1)
    srai        s7, a5, 8                   // i0
    srai        s8, a7, 8
    andi        s5, s7, 31
    andi        s6, s8, 31
    addi        s5, s5, -31
    addi        s6, s6, -31
    srl         t2, t2, s7                  // >> (i0 & 31)
    srl         t3, t3, s8
    srl         t4, t4, s7
    srl         t5, t5, s8
    beqz        s5, .Lwrap0                 // i0 & 31 = 31: bit 1 from the next word
.Lwrap0b:
    beqz        s6, .Lwrap1
.Lwrap1b:
    LAND        t2, t4, a5, a6, s5, s7, ST_TAB0
    LAND        t3, t5, a7, t6, s6, s8, ST_TAB1
    // The terminator k1 = smooth(sd invTw + twO); the limb's k2 = smooth(sd s2 + o2).
    flw         fa0, K_invTw(a0)
    flw         fa1, K_twO(a0)
    flw         fa4, K_s2(a0)
    flw         fa5, K_o2(a0)
    fmadd.s     ft2, ft0, fa0, fa1
    fmadd.s     ft8, ft6, fa0, fa1
    fmadd.s     ft4, ft0, fa4, fa5
    fmadd.s     ft10, ft6, fa4, fa5
    flw         fa2, K_mtwo(a0)
    flw         fa3, K_three(a0)
    fmax.s      ft2, ft2, fs1
    fmax.s      ft8, ft8, fs1
    fmax.s      ft4, ft4, fs1
    fmax.s      ft10, ft10, fs1
    fmin.s      ft2, ft2, fs0
    fmin.s      ft8, ft8, fs0
    fmin.s      ft4, ft4, fs0
    fmin.s      ft10, ft10, fs0
    fmadd.s     ft3, fa2, ft2, fa3          // 3 - 2t
    fmadd.s     ft9, fa2, ft8, fa3
    fmadd.s     ft5, fa2, ft4, fa3
    fmadd.s     ft11, fa2, ft10, fa3
    fmul.s      ft2, ft2, ft2               // t^2
    fmul.s      ft8, ft8, ft8
    fmul.s      ft4, ft4, ft4
    fmul.s      ft10, ft10, ft10
    flw         fa0, K_c02(a0)
    flw         fa1, K_c08(a0)
    fmul.s      ft2, ft2, ft3               // k1
    fmul.s      ft8, ft8, ft9
    fmul.s      ft4, ft4, ft5               // k2
    fmul.s      ft10, ft10, ft11
    // bright = 0.2 max(sd, 0) + 0.8
    fmax.s      ft3, ft0, fs1
    fmax.s      ft9, ft6, fs1
    fmadd.s     ft3, fa0, ft3, fa1
    fmadd.s     ft9, fa0, ft9, fa1
    // The limb: e2 = edge^2, w = e2 edge / 2, lit = (0.78 k2 + 0.22) w,
    // keep = (1 - 0.3 e2)(1 - w).
    fmul.s      ft0, ft1, ft1               // e2
    fmul.s      ft6, ft7, ft7
    flw         fa0, K_half(a0)
    flw         fa1, K_c078(a0)
    flw         fa2, K_c022(a0)
    fmul.s      ft1, ft0, ft1
    fmul.s      ft7, ft6, ft7
    fmadd.s     ft4, fa1, ft4, fa2
    fmadd.s     ft10, fa1, ft10, fa2
    flw         fa3, K_c03(a0)
    fmul.s      ft1, ft1, fa0               // w
    fmul.s      ft7, ft7, fa0
    fnmsub.s    ft0, fa3, ft0, fs0          // 1 - 0.3 e2
    fnmsub.s    ft6, fa3, ft6, fs0
    fmul.s      ft4, ft4, ft1               // lit
    fmul.s      ft10, ft10, ft7
    fsub.s      ft1, fs0, ft1               // 1 - w
    fsub.s      ft7, fs0, ft7
    flw         fs10, K_c107(a0)
    flw         fs11, K_maxRB(a0)
    fmul.s      ft0, ft0, ft1               // keep
    fmul.s      ft6, ft6, ft7
    flw         fa6, K_maxG(a0)
    CHAN        0, fs11, a2
    CHAN        4, fa6, a3
    CHAN        8, fs11, a4
    bnez        ra, .Lfix

.Lnext:
    addi        a2, a2, 4
    addi        a3, a3, 4
    addi        a4, a4, 4
    addi        a1, a1, -1
    bnez        a1, .Lpair

    lw      ra, ST_RA(sp)
    lw      s0, ST_S+0(sp)
    lw      s1, ST_S+4(sp)
    lw      s2, ST_S+8(sp)
    lw      s3, ST_S+12(sp)
    lw      s4, ST_S+16(sp)
    lw      s5, ST_S+20(sp)
    lw      s6, ST_S+24(sp)
    lw      s7, ST_S+28(sp)
    lw      s8, ST_S+32(sp)
    lw      s9, ST_S+36(sp)
    lw      s10, ST_S+40(sp)
    lw      s11, ST_S+44(sp)
    flw     fs0, ST_FS+0(sp)
    flw     fs1, ST_FS+4(sp)
    flw     fs2, ST_FS+8(sp)
    flw     fs3, ST_FS+12(sp)
    flw     fs4, ST_FS+16(sp)
    flw     fs5, ST_FS+20(sp)
    flw     fs6, ST_FS+24(sp)
    flw     fs7, ST_FS+28(sp)
    flw     fs8, ST_FS+32(sp)
    flw     fs9, ST_FS+36(sp)
    flw     fs10, ST_FS+40(sp)
    flw     fs11, ST_FS+44(sp)
    addi    sp, sp, ST_SIZE
.Lret:
    ret

    // --- Out of line.
.Lwrap0:
    lw          s5, 4(t0)
    slli        s5, s5, 1
    or          t2, t2, s5
    lw          s5, 36(t0)
    slli        s5, s5, 1
    or          t4, t4, s5
    j           .Lwrap0b
.Lwrap1:
    lw          s6, 4(t1)
    slli        s6, s6, 1
    or          t3, t3, s6
    lw          s6, 36(t1)
    slli        s6, s6, 1
    or          t5, t5, s6
    j           .Lwrap1b

.Lfix:
    // A mixed pair: the glow ray's output (ray ra - 1) over the Earth's copy.
    addi        t0, ra, -1
    slli        t0, t0, 1
    add         t1, a2, t0
    sh          s9, 0(t1)
    add         t1, a3, t0
    sh          s10, 0(t1)
    add         t1, a4, t0
    sh          s11, 0(t1)
    li          ra, 0
    j           .Lnext

.Lnotboth:
    or          t1, t0, t2
    bnez        t1, .Lmixed
    GLOW        ft0, ft1, ft2, ft3, ft4, ft5, s9, s10, s11
    GLOW        ft6, ft7, ft8, ft9, ft10, ft11, t3, t4, t5
    sh          s9, 0(a2)
    sh          t3, 2(a2)
    sh          s10, 0(a3)
    sh          t4, 2(a3)
    sh          s11, 0(a4)
    sh          t5, 2(a4)
    j           .Lnext

.Lmixed:
    bnez        t0, .Lmixed1
    // Ray 0 off the Earth, ray 1 on it.
    GLOW        ft0, ft1, ft2, ft3, ft4, ft5, s9, s10, s11
    fmv.s       ft0, ft6
    fmv.s       ft1, ft7
    fmv.s       ft2, ft8
    fmv.s       ft3, ft9
    fmv.s       ft4, ft10
    fmv.s       ft5, ft11
    li          ra, 1
    j           .Learth
.Lmixed1:
    // Ray 0 on, ray 1 off.
    GLOW        ft6, ft7, ft8, ft9, ft10, ft11, s9, s10, s11
    fmv.s       ft6, ft0
    fmv.s       ft7, ft1
    fmv.s       ft8, ft2
    fmv.s       ft9, ft3
    fmv.s       ft10, ft4
    fmv.s       ft11, ft5
    li          ra, 2
    j           .Learth

    .size   globe_shade_fpu, .-globe_shade_fpu

// ---------------------------------------------------------------------------------------------
// void globe_shade_tex_fpu(const ShadeTexK* T, int pairs, int16_t* r, int16_t* g, int16_t* b, float fi0,
//                          TexRay* rays);
//
// shadeTexK (globe_kernels.cpp) for rays fi0 .. fi0 + 2 pairs - 1: the surface from the Earth
// texture (docs/EARTH_TEXTURE.md), and each ray's TexRay into rays (when not null: else into a
// pair on the stack, never moved on). The geometry and the terminator are globe_shade_fpu's, the
// limb thinner, two rays at a time; each ray's texel fetch and shading then on its own (TEXTAIL), whose integer
// work (the texels' place, the colour's blend in one register) and floating point (the relief's
// blend, the light) fill each other's waits. Where this takes another road to the C's values:
//   - The glint's pieces are worked out for both rays of a pair and the rays below the threshold
//     given 0 (the C works them out only above it): the same values where they are used.
//   - A mixed pair is shaded as two Earth rays with the other's glow written over it, as above
//     (the glow kept on the stack meanwhile).
// Registers kept through the loop: a0 T, a1 pairs left, a2 a3 a4 the outputs; fs0 1.0, fs1 0.0,
// fs2 the pair's first ray index; s0 the flags, s1 the texture's row bytes, s2 0x07E0F81F, s9
// 0x10001, s10 the relief table, s11 the pair's TexRay; ra which ray of a mixed pair has its glow
// waiting on the stack.
// The loop's constants (u0 .. K1) are loaded again each pair into fs3-fs9, which then hold the
// rays' state.
// ---------------------------------------------------------------------------------------------

// ShadeTexK past its ShadeK (globe_kernels.cpp, which static_asserts the same offsets).
.equ T_face, 348
.equ T_rowBytes, 372
.equ T_relief, 376
.equ T_flags, 380
.equ T_kw0, 384
.equ T_kw1, 388
.equ T_koff, 392
.equ T_gs, 396
.equ T_darkest, 400
.equ T_two, 404
.equ T_c32, 408
.equ T_dN32, 412
.equ T_nm, 424
.equ T_lc, 436
.equ T_lcm, 448
.equ T_qs, 460
.equ T_gain, 464
.equ T_glintMin, 468
.equ T_gFs, 472
.equ T_gc, 476
.equ T_gAs, 488
.equ T_gRs, 492
.equ T_haze, 496
.equ T_limbDark, 500
.equ T_m32, 504
.equ T_c255, 508

// The clouds (ShadeTexK's cface ... cAB).
.equ T_cface, 512
.equ T_cdelta, 536
.equ T_cface1, 560
.equ T_cstride, 584
.equ T_cstride1, 588
.equ T_ctab, 592
.equ T_cfar, 596
.equ T_ckcO, 600
.equ T_clift, 604
.equ T_cdiff, 608
.equ T_cdiffA, 612
.equ T_cdiffB, 616
.equ T_cwarm, 620
.equ T_cgain, 624
.equ T_cthru, 628
.equ T_cday, 632
.equ T_ctint, 644
.equ T_cnight, 656
.equ T_cH, 668
.equ T_cM, 672
.equ T_cshadow, 676
.equ T_cemb, 680
.equ T_clo, 684
.equ T_chi, 688
.equ T_csdHi, 692
.equ T_cAB, 696
// The night (EARTH_TEXTURE.md 6.3): the lights' curve.
.equ T_lin, 700
.equ T_lin1, 704
// The clouds' light by the Sun's height (CloudLight; CLOUDS.md 11.7): the table, its place's scale,
// offset and top.
.equ T_clight, 708
.equ T_clsc, 712
.equ T_cloff, 716
.equ T_clN, 720

// TexRay (globe_kernels.h): iu 0, iv 2, g 4, m 6, face 7; 8 bytes.
.equ TR_SIZE, 8

.equ TEX_RELIEF, 1
.equ TEX_LIGHTS, 2
.equ TEX_GLINT, 4
.equ CLOUD_MIN32, 160   // kCloudMin32: below it, no cloud

.equ TS_RA, 0
.equ TS_S, 4          // s0-s11
.equ TS_FS, 52        // fs0-fs11
.equ TS_GLOW, 100     // a mixed pair's glow, waiting (3 halfwords)
.equ TS_RSTEP, 108    // s11's step a pair: 16, or 0 (no TexRay wanted: s11 at TS_RAYS)
.equ TS_RAYS, 112     // a pair of TexRay written and never read
.equ TS_SIZE, 128
// The cloud kernels' frame goes on: each ray's sd, far flag, P (shadows), and the sample towards
// the Sun's opacity and cloudiness (shadows), ray 0's first.
.equ TS_SD, 128
.equ TS_FAR, 136
.equ TS_P, 144
.equ TS_AS, 168
.equ TS_VS, 176
.equ TS_SIZEC, 192

// A cloud level's value at (iu, iv) (32nds of a texel), one axis after the other as cloudBilinear
// (globe_kernels.cpp): base the face's first texel, stride its rows' bytes. Out: iu, 32 times the
// value rounded down. All six registers are used up.
.macro CLOUDLERP iu, iv, base, stride, fu, fv
    andi        \fu, \iu, 31
    andi        \fv, \iv, 31
    srli        \iu, \iu, 5
    srli        \iv, \iv, 5
    mul         \iv, \iv, \stride
    add         \base, \base, \iu
    add         \base, \base, \iv           // (i0, j0)
    lbu         \iu, 0(\base)
    lbu         \iv, 1(\base)
    add         \base, \base, \stride       // (i0, j0 + 1)
    sub         \iv, \iv, \iu
    mul         \iv, \iv, \fu
    slli        \iu, \iu, 5
    lbu         \stride, 1(\base)
    lbu         \base, 0(\base)
    add         \iu, \iu, \iv               // top
    sub         \stride, \stride, \base
    mul         \stride, \stride, \fu
    slli        \base, \base, 5
    add         \base, \base, \stride       // bottom
    sub         \base, \base, \iu
    mul         \base, \base, \fv
    slli        \iu, \iu, 5
    add         \iu, \iu, \base
    srai        \iu, \iu, 5
.endm

// The clouds' relief (with the shadows): cb (fa7) times clamp(1 - emb (vs - v), lo, hi), vs the
// sample towards the Sun's cloudiness (TS_VS), v the ray's (t4). Scratch: t5 ft5 ft7 ft11 fa3.
.macro CLOUDRELIEF off
    lw          t5, TS_VS+2*\off(sp)
    flw         ft5, T_cemb(a0)
    sub         t5, t5, t4                  // the step towards the Sun
    flw         ft11, T_clo(a0)
    fcvt.s.w    ft7, t5
    flw         fa3, T_chi(a0)
    fnmsub.s    ft7, ft7, ft5, fs0          // 1 - emb (vs - v)
    fmax.s      ft7, ft7, ft11
    fmin.s      ft7, ft7, fa3
    fmul.s      fa7, fa7, ft7               // cb, its relief
.endm

// The clouds' sample towards the Sun for ray off (docs/CLOUDS.md 6.2; shadeTexK's): where the
// cloud that shades the ground point would be, P + (sun - P sd) off (off H / sd, or M with the Sun
// low), its face and place as the texture fetch's, on level 1 for a far ray; its cloudiness (32
// times) to TS_VS and its opacity to TS_AS (0: none there, or no sample when the cloud tops are
// unlit: the cloud's place in the light table not above 0, the colour's own test, so that the lit
// colours never read a TS_VS left by another ray). From the frame's sd, P and far flag. Scratch: t0-t5 s5 s6; fa0-fa7 ft1 ft5
// ft7 ft11.
.macro SHADOWSAMPLE off
    flw         fa0, TS_SD+2*\off(sp)       // sd
    flw         fa1, T_cloff(a0)
    flw         fa2, T_clsc(a0)
    sw          zero, TS_AS+2*\off(sp)      // no shadow, unless
    fmadd.s     fa1, fa0, fa2, fa1          // the cloud's place in its light table
    flt.s       t0, fs1, fa1
    beqz        t0, .Lss9\@                 // the tops unlit (not above 0): no sample
    flw         fa2, T_cM(a0)
    flw         fa3, T_cH(a0)
    flw         fa5, TS_P+6*\off(sp)        // P
    flw         fa6, TS_P+6*\off+4(sp)
    fmul.s      fa4, fa2, fa0               // M sd
    flw         fa7, TS_P+6*\off+8(sp)
    flw         ft1, K_sun(a0)
    flw         ft5, K_sun+4(a0)
    fle.s       t0, fa3, fa4                // H <= M sd: the offset H / sd, else M
    flw         ft7, K_sun+8(a0)
    fnmsub.s    ft1, fa5, fa0, ft1          // sun - P sd
    fnmsub.s    ft5, fa6, fa0, ft5
    fnmsub.s    ft7, fa7, fa0, ft7
    beqz        t0, .Lss1\@
    fdiv.s      fa2, fa3, fa0
.Lss1\@:
    fmadd.s     fa5, ft1, fa2, fa5          // Q = P + (sun - P sd) off
    fmadd.s     fa6, ft5, fa2, fa6
    fmadd.s     fa7, ft7, fa2, fa7
    fsgnjx.s    ft1, fa5, fa5               // |Q|
    fsgnjx.s    ft5, fa6, fa6
    fsgnjx.s    ft7, fa7, fa7
    fmax.s      ft11, ft1, ft5
    fmax.s      ft11, ft11, ft7
    fdiv.s      ft11, fs0, ft11             // r
    // Its face (TFACE's tests): a, b into fa0 fa1, 4 g into t1.
    fle.s       t0, ft5, ft1
    fle.s       t1, ft7, ft1
    and         t0, t0, t1
    bnez        t0, .Lssx\@
    fle.s       t0, ft7, ft5
    bnez        t0, .Lssy\@
    fle.s       t0, fs1, fa7                // z: a = x, b = y
    fmv.s       fa0, fa5
    fmv.s       fa1, fa6
    li          t1, 16
    j           .Lssf\@
.Lssx\@:
    fle.s       t0, fs1, fa5                // x: a = y, b = z
    fmv.s       fa0, fa6
    fmv.s       fa1, fa7
    li          t1, 0
    j           .Lssf\@
.Lssy\@:
    fle.s       t0, fs1, fa6                // y: a = x, b = z
    fmv.s       fa0, fa5
    fmv.s       fa1, fa7
    li          t1, 8
.Lssf\@:
    xori        t0, t0, 1
    slli        t0, t0, 2
    add         t1, t1, t0
    flw         fa2, T_kw0(a0)
    flw         fa3, T_kw1(a0)
    flw         fa4, T_koff(a0)
    fmul.s      fa0, fa0, ft11              // a / m
    fmul.s      fa1, fa1, ft11
    lw          t0, TS_FAR+2*\off(sp)
    add         t1, t1, a0
    fmul.s      ft1, fa0, fa0
    fmul.s      ft5, fa1, fa1
    lw          t4, T_cface(t1)
    lw          t5, T_cstride(a0)
    fmadd.s     ft1, fa3, ft1, fa2
    fmadd.s     ft5, fa3, ft5, fa2
    fmadd.s     ft1, fa0, ft1, fa4
    fmadd.s     ft5, fa1, ft5, fa4
    fcvt.w.s    t2, ft1, rtz                // su
    fcvt.w.s    t3, ft5, rtz                // sv
    beqz        t0, .Lss2\@                 // far: level 1
    addi        t2, t2, 48
    addi        t3, t3, 48
    srli        t2, t2, 2
    srli        t3, t3, 2
    lw          t4, T_cface1(t1)
    lw          t5, T_cstride1(a0)
.Lss2\@:
    CLOUDLERP   t2, t3, t4, t5, s5, s6
    sw          t2, TS_VS+2*\off(sp)
    li          t1, CLOUD_MIN32
    blt         t2, t1, .Lss9\@             // no cloud there
    srli        t1, t2, 2
    lw          t3, T_ctab(a0)
    andi        t1, t1, -8
    add         t1, t1, t3
    flw         ft1, 0(t1)
    flw         ft5, T_cgain(a0)
    fmul.s      ft1, ft1, ft5               // its opacity
    fsw         ft1, TS_AS+2*\off(sp)
.Lss9\@:
.endm

// The face under P and the position on it (EARTH_TEXTURE.md 4.1): fb the face's first texel, ta
// tb the Sun's slope terms Sa - a sd and Sb - b sd, fx fy the face coordinates a / m, b / m. ax ay
// az are |P|, r = 1 / max|P|. The face (4 f) into the ray's TexRay at roff(s11). t0 t1 scratch.
.macro TFACE px, py, pz, ax, ay, az, r, sd, fb, ta, tb, fx, fy, roff
    fle.s       t0, \ay, \ax
    fle.s       t1, \az, \ax
    and         t0, t0, t1
    bnez        t0, .Ltfx\@                 // ax >= ay && ax >= az
    fle.s       t0, \az, \ay
    bnez        t0, .Ltfy\@                 // ay >= az
    fle.s       t0, fs1, \pz                // z: a = x, b = y
    flw         \ta, K_sun(a0)
    flw         \tb, K_sun+4(a0)
    fmul.s      \fx, \px, \r
    fmul.s      \fy, \py, \r
    fnmsub.s    \ta, \px, \sd, \ta
    fnmsub.s    \tb, \py, \sd, \tb
    addi        t1, a0, T_face+16
    j           .Ltfj\@
.Ltfx\@:
    fle.s       t0, fs1, \px                // x: a = y, b = z
    flw         \ta, K_sun+4(a0)
    flw         \tb, K_sun+8(a0)
    fmul.s      \fx, \py, \r
    fmul.s      \fy, \pz, \r
    fnmsub.s    \ta, \py, \sd, \ta
    fnmsub.s    \tb, \pz, \sd, \tb
    addi        t1, a0, T_face
    j           .Ltfj\@
.Ltfy\@:
    fle.s       t0, fs1, \py                // y: a = x, b = z
    flw         \ta, K_sun(a0)
    flw         \tb, K_sun+8(a0)
    fmul.s      \fx, \px, \r
    fmul.s      \fy, \pz, \r
    fnmsub.s    \ta, \px, \sd, \ta
    fnmsub.s    \tb, \pz, \sd, \tb
    addi        t1, a0, T_face+8
.Ltfj\@:
    xori        t0, t0, 1                   // !(P >= 0): the negative face, the next pointer
    slli        t0, t0, 2
    add         t1, t1, t0
    lw          \fb, 0(t1)
    sub         t0, t1, a0
    addi        t0, t0, -T_face             // 4 f
    sb          t0, \roff+7(s11)
.endm

// One ray's texel fetch and shading, its colour stored at byte off of the outputs and its TexRay
// (but the face, TFACE's) at 4 off of s11. In: iu iv the position on the face in 32nds of a texel,
// fb the face's first texel, foot the footprint's flag; k bright lit keep ta tb gp (the
// terminator, brightness, the limb's light and keep, the Sun's slope terms, the glint before the
// land). Scratch: t0-t5 s5 s6 and iu iv fb; fa0-fa7 ft1 ft5 ft7 ft11 fs5 fs6 fs11.
// clouds: the clouds over the ground (shadeTexK's); shadows: with their shadows and relief. Their
// registers, from the texture's place on: t4 the cloudiness (32 times; 0 for none), fa6 the opacity
// A, fa7 the brightness (then cb), ft1 1 - A; after the cloud's blend fa6 the lights' share left.
.macro TEXTAIL iu, iv, fb, foot, k, bright, lit, keep, ta, tb, gp, off, clouds=0, shadows=0
    sh          \iu, 4*\off(s11)            // TexRay: the place
    sh          \iv, 4*\off+2(s11)
.if \shadows
    SHADOWSAMPLE \off
.endif
    // The texels' place, the weights (5 bits: w00 + w01 + w10 + w11 = 32).
    andi        t0, \iu, 31                 // fu
    andi        t1, \iv, 31                 // fv
    srai        \iv, \iv, 5                 // j0
    srai        \iu, \iu, 5                 // i0
    mul         \iv, \iv, s1                // j0 row
    mul         t2, t0, t1
    slli        \iu, \iu, 2
    add         \fb, \fb, \iv
    add         t3, t0, t1
    add         \fb, \fb, \iu               // texel (i0, j0)
    srli        t2, t2, 5                   // w11
    lhu         t4, 0(\fb)                  // c00
    lhu         t5, 4(\fb)                  // c01
    add         \iv, \fb, s1                // texel (i0, j0 + 1)
    sub         t3, t2, t3
    sub         t0, t0, t2                  // w01
    lhu         s5, 0(\iv)                  // c10
    lhu         s6, 4(\iv)                  // c11
    sub         t1, t1, t2                  // w10
    addi        t3, t3, 32                  // w00
    // The colour: the four spread (c 0x10001 & 0x07E0F81F: G R B apart), weighted and summed in
    // one register.
    mul         t4, t4, s9
    mul         t5, t5, s9
    mul         s5, s5, s9
    mul         s6, s6, s9
    and         t4, t4, s2
    and         t5, t5, s2
    and         s5, s5, s2
    and         s6, s6, s2
    mul         t4, t4, t3
    mul         t5, t5, t0
    mul         s5, s5, t1
    mul         s6, s6, t2
    add         t4, t4, t5
    add         t4, t4, s5
    add         t4, t4, s6
    srli        t5, t4, 11
    srli        s5, t4, 21                  // G, 32nds of a step
    andi        t4, t4, 1023                // B
    andi        t5, t5, 1023                // R
    sh          s5, 4*\off+4(s11)            // TexRay: the green
    fcvt.s.w    fa1, s5
    fcvt.s.w    fa0, t5
    fcvt.s.w    fa2, t4
    // The relief codes: all four 255 (water), no slope and no land.
    lbu         t4, 2(\fb)
    lbu         t5, 6(\fb)
    lbu         s5, 2(\iv)
    lbu         s6, 6(\iv)
    fmv.s       fa3, \bright                // br
    fmv.s       fa4, fs1                    // L
    and         \iu, t4, t5
    and         \iu, \iu, s5
    and         \iu, \iu, s6
    xori        \iu, \iu, 255
    beqz        \iu, .Lxw\@
    // Their table entries, and the weights as floats.
    slli        t4, t4, 4
    slli        t5, t5, 4
    slli        s5, s5, 4
    slli        s6, s6, 4
    fcvt.s.w    fa5, t3                     // W00
    fcvt.s.w    fa6, t0                     // W01
    fcvt.s.w    fa7, t1                     // W10
    fcvt.s.w    ft1, t2                     // W11
    add         t4, t4, s10
    add         t5, t5, s10
    add         s5, s5, s10
    add         s6, s6, s10
    andi        \iu, s0, TEX_RELIEF
    beqz        \iu, .Lxr\@
    flt.s       \iu, fs1, \k
    beqz        \iu, .Lxr\@                 // night: no relief
    // The slope, blended: alpha, beta; sun . t; the brightness.
    flw         fs5, 0(t4)
    flw         fs6, 4(t4)
    flw         fs11, 0(t5)
    flw         ft5, 4(t5)
    fmul.s      fs5, fa5, fs5
    fmul.s      fs6, fa5, fs6
    flw         ft7, 0(s5)
    flw         ft11, 4(s5)
    fmadd.s     fs5, fa6, fs11, fs5
    fmadd.s     fs6, fa6, ft5, fs6
    flw         fs11, 0(s6)
    flw         ft5, 4(s6)
    fmadd.s     fs5, fa7, ft7, fs5
    fmadd.s     fs6, fa7, ft11, fs6
    flw         ft7, T_gs(a0)
    fmadd.s     fs5, ft1, fs11, fs5         // alpha
    fmadd.s     fs6, ft1, ft5, fs6          // beta
    flw         ft11, T_darkest(a0)
    fmul.s      fs5, fs5, \ta
    fmadd.s     fs5, fs6, \tb, fs5          // rel = beta TB + alpha TA
    fnmsub.s    fs5, fs5, ft7, \bright      // bright - rel gs
    fmax.s      fa3, fs5, ft11
.Lxr\@:
    fle.s       \iu, fs0, \k
    beqz        \iu, .Lxl\@                 // not full day: the land's night colour
    flt.s       \iu, fs1, \gp
    beqz        \iu, .Lxw\@                 // day without the glint: no land needed
.Lxl\@:
    flw         fs5, 8(t4)
    flw         fs6, 8(t5)
    flw         fs11, 8(s5)
    flw         ft5, 8(s6)
    fmul.s      fa4, fa5, fs5
    fmadd.s     fa4, fa6, fs6, fa4
    fmadd.s     fa4, fa7, fs11, fa4
    fmadd.s     fa4, ft1, ft5, fa4          // L, 32nds
.Lxw\@:
.if \clouds
    // The cloudiness under the ray: the texture's place and weights on the cloud level that has its
    // N (a texel's cloud byte at its texture word's address / 4 + cdelta[f]); a far ray's from level
    // 1 (out of line).
    lbu         t4, 4*\off+7(s11)           // 4 f
    lw          \iu, TS_FAR+2*\off(sp)
    add         t4, t4, a0
    bnez        \iu, .Lxcf\@               // a far ray
    lw          t5, T_cdelta(t4)
    srli        s5, \fb, 2
    srli        s6, \iv, 2
    add         s5, s5, t5
    add         s6, s6, t5
    lbu         t4, 0(s5)
    lbu         t5, 1(s5)
    lbu         s5, 0(s6)
    lbu         s6, 1(s6)
    mul         t4, t4, t3
    mul         t5, t5, t0
    mul         s5, s5, t1
    mul         s6, s6, t2
    add         t4, t4, t5
    add         s5, s5, s6
    add         t4, t4, s5                  // 32 times the cloudiness
.Lxcv\@:
    // Its opacity A (times the gain) and brightness from the table; none below CLOUD_MIN32.
    li          t5, CLOUD_MIN32
    blt         t4, t5, .Lxc0\@
    srli        t5, t4, 2
    lw          s5, T_ctab(a0)
    andi        t5, t5, -8
    add         t5, t5, s5
    flw         fa6, 0(t5)
    flw         ft5, T_cgain(a0)
    flw         fa7, 4(t5)                  // its brightness
    fmul.s      fa6, fa6, ft5               // A
    fsub.s      ft1, fs0, fa6               // 1 - A
    j           .Lxc1\@
.Lxc0\@:
    li          t4, 0                       // no cloud
    fmv.s       ft1, fs0                    // 1 - A with none
.Lxc1\@:
.if \shadows
    // The ground in the shadow of the cloud towards the Sun: br (1 - shadow As (1 - A)).
    flw         ft5, TS_AS+2*\off(sp)
    flw         ft7, T_cshadow(a0)
    fmul.s      ft5, ft7, ft5
    fnmsub.s    ft5, ft5, ft1, fs0
    fmul.s      fa3, fa3, ft5
.endif
.endif
    // Day, night or between.
    fadd.s      fa3, fa3, fa3               // br 2
    fle.s       \iu, fs0, \k
    beqz        \iu, .Lxn\@
    fmul.s      fa0, fa0, fa3
    fmul.s      fa1, fa1, fa3
    fmul.s      fa2, fa2, fa3
    j           .Lxc\@
.if \clouds
.Lxcf\@:
    // A far ray's cloudiness: level 1's place (iu + 48) >> 2 from the TexRay's, one axis after the
    // other. \iv is the texture's next row again afterwards.
    lw          t5, T_cface1(t4)
    lhu         s5, 4*\off(s11)
    lhu         s6, 4*\off+2(s11)
    lw          \iu, T_cstride1(a0)
    addi        s5, s5, 48
    addi        s6, s6, 48
    srli        s5, s5, 2
    srli        s6, s6, 2
    CLOUDLERP   s5, s6, t5, \iu, t4, \iv
    mv          t4, s5
    add         \iv, \fb, s1
    j           .Lxcv\@
.endif
.Lxn\@:
    flw         ft5, T_dN32(a0)
    flw         ft7, T_dN32+4(a0)
    flw         ft11, T_dN32+8(a0)
    flw         fs5, K_nO(a0)
    flw         fs6, K_nO+4(a0)
    flw         fs11, K_nO+8(a0)
    fmadd.s     ft5, ft5, fa4, fs5          // dN L + nO
    fmadd.s     ft7, ft7, fa4, fs6
    fmadd.s     ft11, ft11, fa4, fs11
    flw         fs5, T_nm(a0)
    flw         fs6, T_nm+4(a0)
    flw         fs11, T_nm+8(a0)
    fmadd.s     ft5, fa0, fs5, ft5          // night: C nm + .
    fmadd.s     ft7, fa1, fs6, ft7
    fmadd.s     ft11, fa2, fs11, ft11
    flt.s       \iu, fs1, \k
    beqz        \iu, .Lxnn\@
    fmsub.s     fa0, fa0, fa3, ft5          // C br2 - night
    fmsub.s     fa1, fa1, fa3, ft7
    fmsub.s     fa2, fa2, fa3, ft11
    fmadd.s     fa0, fa0, \k, ft5           // (.) k + night
    fmadd.s     fa1, fa1, \k, ft7
    fmadd.s     fa2, fa2, \k, ft11
    j           .Lxc\@
.Lxnn\@:
    fmv.s       fa0, ft5
    fmv.s       fa1, ft7
    fmv.s       fa2, ft11
.Lxc\@:
    fmul.s      fa5, fa3, \k                // TexRay's share: br2 k (fa5 kept to the end)
    // The glint: by day (k > 0), gp > 0.
    flt.s       \iu, fs1, \gp
    beqz        \iu, .Lxg\@
    flt.s       \iu, fs1, \k
    beqz        \iu, .Lxg\@
    flw         ft5, T_c32(a0)
    flw         ft7, T_gc(a0)
    flw         ft11, T_gc+4(a0)
    fnmsub.s    ft5, fa4, ft5, fs0          // 1 - L / 32
    flw         fs5, T_gc+8(a0)
    fmul.s      ft5, \gp, ft5
    fmul.s      ft5, ft5, \k
    fmadd.s     fa0, ft7, ft5, fa0
    fmadd.s     fa1, ft11, ft5, fa1
    fmadd.s     fa2, fs5, ft5, fa2
.Lxg\@:
.if \clouds
    // The cloud over the ground (and the glint): its light kc (the terminator lifted), cb (dimmer with
    // the Sun low; with the shadows, its relief), the sunset's warmth; then col + (cc - col) A.
    beqz        t4, .Lxk\@
    flw         fs5, TS_SD+2*\off(sp)       // sd
    flw         fs6, T_clsc(a0)
    flw         fs11, T_cloff(a0)
    flw         ft5, T_clN(a0)
    fmadd.s     fs5, fs5, fs6, fs11         // its place in the light table: sd scale + off
    fle.s       \iu, ft5, fs5
    beqz        \iu, .Lxks\@
    // The Sun high on the cloud (the place at or past the table's top): the formula's values there in
    // fewer steps, cb = cAB TB and the day colour.
    flw         ft7, T_cAB(a0)
    fmul.s      fa7, ft7, fa7               // cb
.if \shadows
    CLOUDRELIEF \off
.endif
    flw         ft5, T_cday(a0)
    flw         ft7, T_cday+4(a0)
    flw         ft11, T_cday+8(a0)
    fmsub.s     ft5, fa7, ft5, fa0          // cb day - col
    fmsub.s     ft7, fa7, ft7, fa1
    fmsub.s     ft11, fa7, ft11, fa2
    j           .Lxkd\@
.Lxks\@:
    // The twilight band (0 < place < N): the cloud's light from the table's entry (int) place, cc =
    // cb P + N; at or below 0 the cloud's top is in the night.
    flt.s       \iu, fs1, fs5
    beqz        \iu, .Lxkn\@
    lw          s5, T_clight(a0)
    fcvt.w.s    s6, fs5, rtz
    slli        s6, s6, 5
    add         s5, s5, s6                  // the entry: P (3), 0, N (3), 0
.if \shadows
    CLOUDRELIEF \off                        // cb = TB times the relief
.endif
    flw         ft5, 0(s5)
    flw         ft7, 4(s5)
    flw         ft11, 8(s5)
    flw         fs5, 16(s5)
    flw         fs6, 20(s5)
    flw         fs11, 24(s5)
    fmadd.s     ft5, fa7, ft5, fs5          // cc = cb P + N
    fmadd.s     ft7, fa7, ft7, fs6
    fmadd.s     ft11, fa7, ft11, fs11
    fsub.s      ft5, ft5, fa0               // cc - col
    fsub.s      ft7, ft7, fa1
    fsub.s      ft11, ft11, fa2
    j           .Lxkd\@
.Lxkn\@:
    flw         fs5, T_cnight(a0)
    flw         fa3, T_cnight+4(a0)
    flw         fa4, T_cnight+8(a0)
    fsub.s      ft5, fs5, fa0               // unlit (kc 0): night - col
    fsub.s      ft7, fa3, fa1
    fsub.s      ft11, fa4, fa2
.Lxkd\@:
    fmadd.s     fa0, ft5, fa6, fa0          // col + (cc - col) A
    fmadd.s     fa1, ft7, fa6, fa1
    fmadd.s     fa2, ft11, fa6, fa2
    flw         ft5, T_cthru(a0)
    fmul.s      fa5, fa5, ft1               // the texture's share: what the cloud leaves of it
    fnmsub.s    fa6, ft5, fa6, fs0          // the lights' share: 1 - 0.65 A
    j           .Lxke\@
.Lxk\@:
    fmv.s       fa6, fs0                    // no cloud: the lights whole
.Lxke\@:
.endif
    // The lights: not in full day; their codes blended as integers, then ql (ql lin1 + lin).
    andi        \iu, s0, TEX_LIGHTS
    beqz        \iu, .Lxq\@
    fle.s       \iu, fs0, \k
    bnez        \iu, .Lxq\@
    lbu         t4, 3(\fb)
    lbu         t5, 7(\fb)
    lbu         s5, 3(\iv)
    lbu         s6, 7(\iv)
    mul         t4, t4, t3
    mul         t5, t5, t0
    mul         s5, s5, t1
    mul         s6, s6, t2
    add         t4, t4, t5
    add         s5, s5, s6
    add         t4, t4, s5
    beqz        t4, .Lxq\@
    fcvt.s.w    ft5, t4
    flw         ft7, T_qs(a0)
    flw         ft11, T_gain(a0)
    flw         fs5, T_lc(a0)
    fmul.s      ft5, ft5, ft7               // ql
    flw         fa3, T_lin1(a0)
    flw         fa4, T_lin(a0)
    fnmsub.s    ft11, ft11, \k, ft11        // gain (1 - k)
    flw         fs6, T_lc+4(a0)
    fmadd.s     fa3, ft5, fa3, fa4          // ql lin1 + lin
    flw         fs11, T_lc+8(a0)
    fmul.s      ft5, ft5, fa3               // ql (ql lin1 + lin)
    fmul.s      ft5, ft5, ft11              // lg
.if \clouds
    fmul.s      ft5, ft5, fa6               // through the cloud
.endif
    flw         ft7, T_lcm(a0)
    flw         ft11, T_lcm+4(a0)
    fnmsub.s    fs5, fs5, fa0, ft7          // lcm - lc col
    flw         ft7, T_lcm+8(a0)
    fnmsub.s    fs6, fs6, fa1, ft11
    fnmsub.s    fs11, fs11, fa2, ft7
    fmadd.s     fa0, ft5, fs5, fa0          // col + lg (.)
    fmadd.s     fa1, ft5, fs6, fa1
    fmadd.s     fa2, ft5, fs11, fa2
.Lxq\@:
    // The limb (keep, the atmosphere's light), the footprint, the clamp.
    flw         ft5, K_atm(a0)
    flw         ft7, K_atm+4(a0)
    flw         ft11, K_atm+8(a0)
    fmul.s      fa0, fa0, \keep
    fmul.s      fa1, fa1, \keep
    fmul.s      fa2, fa2, \keep
    fmul.s      fa5, fa5, \keep              // (br2 k) keep
    fmadd.s     fa0, ft5, \lit, fa0
    fmadd.s     fa1, ft7, \lit, fa1
    fmadd.s     fa2, ft11, \lit, fa2
    beqz        \foot, .Lxf\@
    flw         ft5, K_c107(a0)
    flw         ft7, K_foot(a0)
    fmul.s      fa5, fa5, ft5               // [1.07]
    flw         ft11, K_foot+4(a0)
    flw         fs5, K_foot+8(a0)
    fmadd.s     fa0, fa0, ft5, ft7
    fmadd.s     fa1, fa1, ft5, ft11
    fmadd.s     fa2, fa2, ft5, fs5
.Lxf\@:
    // The clamp and the outputs; TexRay's share ((br2 k) keep)[1.07] 32, clamped to 0 .. 255,
    // between them.
    flw         ft5, K_maxRB(a0)
    flw         ft7, K_maxG(a0)
    flw         ft11, T_m32(a0)
    fmin.s      fa0, fa0, ft5
    fmin.s      fa1, fa1, ft7
    fmul.s      fa5, fa5, ft11
    fmin.s      fa2, fa2, ft5
    flw         ft7, T_c255(a0)
    fcvt.w.s    t4, fa0, rtz
    fcvt.w.s    t5, fa1, rtz
    fmax.s      fa5, fa5, fs1
    fcvt.w.s    s5, fa2, rtz
    sh          t4, \off(a2)
    fmin.s      fa5, fa5, ft7
    sh          t5, \off(a3)
    sh          s5, \off(a4)
    fcvt.w.s    t4, fa5, rtz
    sb          t4, 4*\off+6(s11)
.endm

// The kernel, as a macro: name, and whether it draws the clouds (clouds) and their shadows and
// relief (shadows). Its labels are each expansion's own (\@).
.macro SHADETEX name, clouds, shadows
    .align  2
    .global \name
    .type   \name, @function
\name:
    blez    a1, .Ltret\@
.if \clouds
    addi    sp, sp, -TS_SIZEC
.else
    addi    sp, sp, -TS_SIZE
.endif
    sw      ra, TS_RA(sp)
    sw      s0, TS_S+0(sp)
    sw      s1, TS_S+4(sp)
    sw      s2, TS_S+8(sp)
    sw      s3, TS_S+12(sp)
    sw      s4, TS_S+16(sp)
    sw      s5, TS_S+20(sp)
    sw      s6, TS_S+24(sp)
    sw      s7, TS_S+28(sp)
    sw      s8, TS_S+32(sp)
    sw      s9, TS_S+36(sp)
    sw      s10, TS_S+40(sp)
    sw      s11, TS_S+44(sp)
    fsw     fs0, TS_FS+0(sp)
    fsw     fs1, TS_FS+4(sp)
    fsw     fs2, TS_FS+8(sp)
    fsw     fs3, TS_FS+12(sp)
    fsw     fs4, TS_FS+16(sp)
    fsw     fs5, TS_FS+20(sp)
    fsw     fs6, TS_FS+24(sp)
    fsw     fs7, TS_FS+28(sp)
    fsw     fs8, TS_FS+32(sp)
    fsw     fs9, TS_FS+36(sp)
    fsw     fs10, TS_FS+40(sp)
    fsw     fs11, TS_FS+44(sp)
    fmv.s   fs2, fa0
    flw     fs0, K_one(a0)
    fmv.w.x fs1, zero
    lw      s0, T_flags(a0)
    lw      s1, T_rowBytes(a0)
    li      s2, 0x07E0F81F
    li      s9, 0x10001
    lw      s10, T_relief(a0)
    li      ra, 0
    mv      s11, a5                     // the TexRays, or a pair on the stack
    li      t0, 2*TR_SIZE
    bnez    a5, 1f
    addi    s11, sp, TS_RAYS
    li      t0, 0
1:
    sw      t0, TS_RSTEP(sp)

.Ltpair\@:
    flw         fs3, K_u0(a0)
    flw         fs4, K_du(a0)
    flw         fs5, K_eA(a0)
    flw         fs6, K_eR(a0)
    flw         fs7, K_eF(a0)
    flw         fs8, K_lv(a0)
    flw         fs9, K_K1(a0)
    // --- Both rays: d = A + R u - F u^2, e = E.d, D = e^2 - K1 |d|^4, inv = 1 / |d|^2.
    fadd.s      fa0, fs2, fs0               // the second ray's index
    fmadd.s     fa1, fs4, fs2, fs3          // u = du i + u0
    fmadd.s     fa2, fs4, fa0, fs3
    fadd.s      fs2, fa0, fs0               // the next pair's
    fmul.s      fa3, fa1, fa1               // u^2
    fmul.s      fa4, fa2, fa2
    fmadd.s     ft0, fa1, fs6, fs5          // u eR + eA
    fmadd.s     ft6, fa2, fs6, fs5
    fadd.s      fa5, fa3, fs8               // |d| = u^2 + (1 + v^2)
    fadd.s      fa6, fa4, fs8
    fnmsub.s    ft0, fa3, fs7, ft0          // e = - u^2 eF + .
    fnmsub.s    ft6, fa4, fs7, ft6
    fmul.s      fa5, fa5, fa5               // |d|^2
    fmul.s      fa6, fa6, fa6
    fdiv.s      ft2, fs0, fa5               // inv
    fdiv.s      ft8, fs0, fa6
    fmul.s      fa5, fs9, fa5               // K1 |d|^2
    fmul.s      fa6, fs9, fa6
    flw         fa7, K_A(a0)
    flw         fs10, K_R(a0)
    flw         fs11, K_F(a0)
    fmsub.s     ft1, ft0, ft0, fa5          // D
    fmsub.s     ft7, ft6, ft6, fa6
    fmadd.s     ft3, fs10, fa1, fa7         // dx = - F u^2 + (R u + A)
    fmadd.s     ft9, fs10, fa2, fa7
    flw         fa7, K_A+4(a0)
    flw         fs10, K_R+4(a0)
    fnmsub.s    ft3, fs11, fa3, ft3
    fnmsub.s    ft9, fs11, fa4, ft9
    flw         fs11, K_F+4(a0)
    fmadd.s     ft4, fs10, fa1, fa7         // dy
    fmadd.s     ft10, fs10, fa2, fa7
    flw         fa7, K_A+8(a0)
    flw         fs10, K_R+8(a0)
    fnmsub.s    ft4, fs11, fa3, ft4
    fnmsub.s    ft10, fs11, fa4, ft10
    flw         fs11, K_F+8(a0)
    fmadd.s     ft5, fs10, fa1, fa7         // dz
    fmadd.s     ft11, fs10, fa2, fa7
    fle.s       t0, fs1, ft1                // D >= 0
    flt.s       t1, ft0, fs1                // e < 0
    fnmsub.s    ft5, fs11, fa3, ft5
    fnmsub.s    ft11, fs11, fa4, ft11
    and         t0, t0, t1                  // ray 0 on the Earth
    fle.s       t2, fs1, ft7
    flt.s       t1, ft6, fs1
    and         t2, t2, t1                  // ray 1
    // The glint's d.sun / |d| (fs3 fs4; d.sun = As + Rs u - Fs u^2) and 1 / |d| (fs5 fs6).
    andi        t1, s0, TEX_GLINT
    beqz        t1, 1f
    flw         fa5, T_gAs(a0)
    flw         fa6, T_gRs(a0)
    flw         fa7, T_gFs(a0)
    fadd.s      fs5, fa3, fs8               // |d|
    fadd.s      fs6, fa4, fs8
    fmadd.s     fs3, fa6, fa1, fa5
    fmadd.s     fs4, fa6, fa2, fa5
    fmul.s      fs5, fs5, ft2               // 1 / |d| as |d| / |d|^2
    fmul.s      fs6, fs6, ft8
    fnmsub.s    fs3, fa7, fa3, fs3
    fnmsub.s    fs4, fa7, fa4, fs4
    fmul.s      fs3, fs3, fs5
    fmul.s      fs4, fs4, fs6
1:
    and         t1, t0, t2
    beqz        t1, .Ltnotboth\@

.Ltearth\@:
    // --- Both on the Earth. The distance, the surface point P = E - d tn, the limb's edge.
    fsqrt.s     fa0, ft1
    fsqrt.s     fa1, ft7
    flw         fa2, K_E(a0)
    flw         fa3, K_E+4(a0)
    flw         fa4, K_E+8(a0)
    fnmsub.s    ft1, ft1, ft2, fs0          // edge = 1 - D inv
    fnmsub.s    ft7, ft7, ft8, fs0
    andi        t1, s0, TEX_GLINT
    beqz        t1, 2f
    fadd.s      fa5, fa0, fa0               // the glint: 2 sqrt(D) / |d|
    fadd.s      fa6, fa1, fa1
    fmul.s      fs5, fa5, fs5
    fmul.s      fs6, fa6, fs6
2:
    fadd.s      fa0, ft0, fa0               // e + sqrt D
    fadd.s      fa1, ft6, fa1
    fmul.s      fa0, fa0, ft2               // tn
    fmul.s      fa1, fa1, ft8
    fnmsub.s    ft3, ft3, fa0, fa2          // P
    fnmsub.s    ft9, ft9, fa1, fa2
    fnmsub.s    ft4, ft4, fa0, fa3
    fnmsub.s    ft10, ft10, fa1, fa3
    fnmsub.s    ft5, ft5, fa0, fa4
    fnmsub.s    ft11, ft11, fa1, fa4
.if \clouds
    // The far rays, whose clouds come from level 1 (their spacing on the ground past cfar's):
    // tn^2 > cfar (1 - edge), a flag for each ray's tail.
    flw         fa7, T_cfar(a0)
    fsub.s      fa2, fs0, ft1               // 1 - edge
    fsub.s      fa3, fs0, ft7
    fmul.s      fa5, fa0, fa0               // tn^2
    fmul.s      fa6, fa1, fa1
    fmul.s      fa2, fa2, fa7
    fmul.s      fa3, fa3, fa7
    flt.s       t1, fa2, fa5
    flt.s       t2, fa3, fa6
    sw          t1, TS_FAR(sp)
    sw          t2, TS_FAR+4(sp)
.endif
    // The face's scale 1 / max|P| (its divide runs under the dot products).
    fsgnjx.s    fa0, ft3, ft3
    fsgnjx.s    fa3, ft9, ft9
    fsgnjx.s    fa1, ft4, ft4
    fsgnjx.s    fa4, ft10, ft10
    fsgnjx.s    fa2, ft5, ft5
    fsgnjx.s    fa5, ft11, ft11
    fmax.s      ft2, fa0, fa1
    fmax.s      ft8, fa3, fa4
    fmax.s      ft2, ft2, fa2
    fmax.s      ft8, ft8, fa5
    fdiv.s      ft2, fs0, ft2               // r
    fdiv.s      ft8, fs0, ft8
    // sd = P.sun; the footprint: P.sat > cosFoot.
    flw         fa6, K_sun(a0)
    flw         fa7, K_sun+4(a0)
    flw         fs10, K_sun+8(a0)
    fmul.s      ft0, ft3, fa6
    fmul.s      ft6, ft9, fa6
    flw         fa6, K_sat(a0)
    fmadd.s     ft0, ft4, fa7, ft0
    fmadd.s     ft6, ft10, fa7, ft6
    flw         fa7, K_sat+4(a0)
    fmadd.s     ft0, ft5, fs10, ft0         // sd
    fmadd.s     ft6, ft11, fs10, ft6
    fmul.s      fs10, ft3, fa6
    fmul.s      fs11, ft9, fa6
    flw         fa6, K_sat+8(a0)
    fmadd.s     fs10, ft4, fa7, fs10
    fmadd.s     fs11, ft10, fa7, fs11
    flw         fa7, K_cosFoot(a0)
    fmadd.s     fs10, ft5, fa6, fs10
    fmadd.s     fs11, ft11, fa6, fs11
    flt.s       s3, fa7, fs10
    flt.s       s4, fa7, fs11
.if \clouds
    // The cloud kernels: each ray's sd (and P, for the shadows) kept for its tail.
    fsw         ft0, TS_SD(sp)
    fsw         ft6, TS_SD+4(sp)
.if \shadows
    fsw         ft3, TS_P(sp)
    fsw         ft4, TS_P+4(sp)
    fsw         ft5, TS_P+8(sp)
    fsw         ft9, TS_P+12(sp)
    fsw         ft10, TS_P+16(sp)
    fsw         ft11, TS_P+20(sp)
.endif
.endif
    // The faces: s7 s8, TA TB in fs7 fs8 and fs9 fs10, the face coordinates fa6 fa7 and fa0 fa1.
    TFACE       ft3, ft4, ft5, fa0, fa1, fa2, ft2, ft0, s7, fs7, fs8, fa6, fa7, 0
    TFACE       ft9, ft10, ft11, fa3, fa4, fa5, ft8, ft6, s8, fs9, fs10, fa0, fa1, TR_SIZE
    // The warp (EARTH_TEXTURE.md 4.2): iu = (int)(x (kw1 x^2 + kw0) + koff), 32nds of a texel.
    flw         fa2, T_kw0(a0)
    flw         fa3, T_kw1(a0)
    flw         fa4, T_koff(a0)
    fmul.s      ft3, fa6, fa6
    fmul.s      ft4, fa7, fa7
    fmul.s      ft9, fa0, fa0
    fmul.s      ft10, fa1, fa1
    fmadd.s     ft3, fa3, ft3, fa2
    fmadd.s     ft4, fa3, ft4, fa2
    fmadd.s     ft9, fa3, ft9, fa2
    fmadd.s     ft10, fa3, ft10, fa2
    fmadd.s     ft3, fa6, ft3, fa4
    fmadd.s     ft4, fa7, ft4, fa4
    fmadd.s     ft9, fa0, ft9, fa4
    fmadd.s     ft10, fa1, ft10, fa4
    fcvt.w.s    a5, ft3, rtz                // iu
    fcvt.w.s    a6, ft4, rtz                // iv
    fcvt.w.s    a7, ft9, rtz
    fcvt.w.s    t6, ft10, rtz
    // The glint before the land: rs = sqi sd + dsi; above the threshold rs^16 max(sd, 0) (out of
    // line: near the Sun's reflection only), else 0.
    andi        t1, s0, TEX_GLINT
    beqz        t1, 3f
    fmadd.s     fa0, fs5, ft0, fs3
    fmadd.s     fa1, fs6, ft6, fs4
    flw         fa2, T_glintMin(a0)
    fmv.s       fs3, fs1
    fmv.s       fs4, fs1
    flt.s       t1, fa2, fa0
    flt.s       t2, fa2, fa1
    or          t3, t1, t2
    bnez        t3, .Ltglint\@
    j           .Ltgdone\@
3:
    fmv.s       fs3, fs1
    fmv.s       fs4, fs1
.Ltgdone\@:
    // The terminator k1 = smooth(sd invTw + twO); the limb's k2 = smooth(sd s2 + o2).
    flw         fa0, K_invTw(a0)
    flw         fa1, K_twO(a0)
    flw         fa4, K_s2(a0)
    flw         fa5, K_o2(a0)
    fmadd.s     ft2, ft0, fa0, fa1
    fmadd.s     ft8, ft6, fa0, fa1
    fmadd.s     ft4, ft0, fa4, fa5
    fmadd.s     ft10, ft6, fa4, fa5
    flw         fa2, K_mtwo(a0)
    flw         fa3, K_three(a0)
    fmax.s      ft2, ft2, fs1
    fmax.s      ft8, ft8, fs1
    fmax.s      ft4, ft4, fs1
    fmax.s      ft10, ft10, fs1
    fmin.s      ft2, ft2, fs0
    fmin.s      ft8, ft8, fs0
    fmin.s      ft4, ft4, fs0
    fmin.s      ft10, ft10, fs0
    fmadd.s     ft3, fa2, ft2, fa3          // 3 - 2t
    fmadd.s     ft9, fa2, ft8, fa3
    fmadd.s     ft5, fa2, ft4, fa3
    fmadd.s     ft11, fa2, ft10, fa3
    fmul.s      ft2, ft2, ft2               // t^2
    fmul.s      ft8, ft8, ft8
    fmul.s      ft4, ft4, ft4
    fmul.s      ft10, ft10, ft10
    flw         fa0, K_c02(a0)
    flw         fa1, K_c08(a0)
    fmul.s      ft2, ft2, ft3               // k1
    fmul.s      ft8, ft8, ft9
    fmul.s      ft4, ft4, ft5               // k2
    fmul.s      ft10, ft10, ft11
    // bright = 0.2 max(sd, 0) + 0.8
    fmax.s      ft3, ft0, fs1
    fmax.s      ft9, ft6, fs1
    fmadd.s     ft3, fa0, ft3, fa1
    fmadd.s     ft9, fa0, ft9, fa1
    // The limb: e4 = edge^4, w = e4^3 haze, lit = (0.78 k2 + 0.22) w,
    // keep = (1 - limbDark e4)(1 - w).
    fmul.s      ft0, ft1, ft1               // e2
    fmul.s      ft6, ft7, ft7
    flw         fa0, T_haze(a0)
    flw         fa1, K_c078(a0)
    flw         fa2, K_c022(a0)
    fmul.s      ft0, ft0, ft0               // e4
    fmul.s      ft6, ft6, ft6
    fmadd.s     ft4, fa1, ft4, fa2
    fmadd.s     ft10, fa1, ft10, fa2
    flw         fa3, T_limbDark(a0)
    fmul.s      ft1, ft0, ft0               // e8
    fmul.s      ft7, ft6, ft6
    fnmsub.s    fa4, fa3, ft0, fs0          // 1 - limbDark e4
    fnmsub.s    fa5, fa3, ft6, fs0
    fmul.s      ft1, ft1, ft0               // e12
    fmul.s      ft7, ft7, ft6
    fmul.s      ft1, ft1, fa0               // w
    fmul.s      ft7, ft7, fa0
    fmul.s      ft4, ft4, ft1               // lit
    fmul.s      ft10, ft10, ft7
    fsub.s      ft1, fs0, ft1               // 1 - w
    fsub.s      ft7, fs0, ft7
    fmul.s      ft0, fa4, ft1               // keep
    fmul.s      ft6, fa5, ft7
    // --- Each ray's texels and colour.
    TEXTAIL     a5, a6, s7, s3, ft2, ft3, ft4, ft0, fs7, fs8, fs3, 0, \clouds, \shadows
    TEXTAIL     a7, t6, s8, s4, ft8, ft9, ft10, ft6, fs9, fs10, fs4, 2, \clouds, \shadows
    bnez        ra, .Ltfix\@

.Ltnext\@:
    lw          t0, TS_RSTEP(sp)
    addi        a2, a2, 4
    addi        a3, a3, 4
    addi        a4, a4, 4
    add         s11, s11, t0
    addi        a1, a1, -1
    bnez        a1, .Ltpair\@

    lw      ra, TS_RA(sp)
    lw      s0, TS_S+0(sp)
    lw      s1, TS_S+4(sp)
    lw      s2, TS_S+8(sp)
    lw      s3, TS_S+12(sp)
    lw      s4, TS_S+16(sp)
    lw      s5, TS_S+20(sp)
    lw      s6, TS_S+24(sp)
    lw      s7, TS_S+28(sp)
    lw      s8, TS_S+32(sp)
    lw      s9, TS_S+36(sp)
    lw      s10, TS_S+40(sp)
    lw      s11, TS_S+44(sp)
    flw     fs0, TS_FS+0(sp)
    flw     fs1, TS_FS+4(sp)
    flw     fs2, TS_FS+8(sp)
    flw     fs3, TS_FS+12(sp)
    flw     fs4, TS_FS+16(sp)
    flw     fs5, TS_FS+20(sp)
    flw     fs6, TS_FS+24(sp)
    flw     fs7, TS_FS+28(sp)
    flw     fs8, TS_FS+32(sp)
    flw     fs9, TS_FS+36(sp)
    flw     fs10, TS_FS+40(sp)
    flw     fs11, TS_FS+44(sp)
.if \clouds
    addi    sp, sp, TS_SIZEC
.else
    addi    sp, sp, TS_SIZE
.endif
.Ltret\@:
    ret

    // --- Out of line.
.Ltglint\@:
    // rs^16 max(sd, 0) for the rays above the glint's threshold (t1, t2).
    fmax.s      fa5, ft0, fs1
    fmax.s      fa6, ft6, fs1
    fmul.s      fa3, fa0, fa0
    fmul.s      fa4, fa1, fa1
    fmul.s      fa3, fa3, fa3
    fmul.s      fa4, fa4, fa4
    fmul.s      fa3, fa3, fa3
    fmul.s      fa4, fa4, fa4
    fmul.s      fa3, fa3, fa3
    fmul.s      fa4, fa4, fa4
    beqz        t1, 7f
    fmul.s      fs3, fa3, fa5
7:
    beqz        t2, .Ltgdone\@
    fmul.s      fs4, fa4, fa6
    j           .Ltgdone\@

.Ltfix\@:
    // A mixed pair: the glow ray's output (ray ra - 1) over the Earth's copy, and its TexRay none.
    addi        t0, ra, -1
    slli        t1, t0, 3
    add         t1, t1, s11
    li          t2, 0xFF000000
    sw          zero, 0(t1)
    sw          t2, 4(t1)
    slli        t0, t0, 1
    lh          t2, TS_GLOW(sp)
    add         t1, a2, t0
    sh          t2, 0(t1)
    lh          t2, TS_GLOW+2(sp)
    add         t1, a3, t0
    sh          t2, 0(t1)
    lh          t2, TS_GLOW+4(sp)
    add         t1, a4, t0
    sh          t2, 0(t1)
    li          ra, 0
    j           .Ltnext\@

.Ltnotboth\@:
    or          t1, t0, t2
    bnez        t1, .Ltmixed\@
    GLOW        ft0, ft1, ft2, ft3, ft4, ft5, a5, a6, a7
    GLOW        ft6, ft7, ft8, ft9, ft10, ft11, t3, t4, t5
    sh          a5, 0(a2)
    sh          t3, 2(a2)
    sh          a6, 0(a3)
    sh          t4, 2(a3)
    sh          a7, 0(a4)
    sh          t5, 2(a4)
    li          t2, 0xFF000000              // both TexRay none
    sw          zero, 0(s11)
    sw          t2, 4(s11)
    sw          zero, TR_SIZE(s11)
    sw          t2, TR_SIZE+4(s11)
    j           .Ltnext\@

.Ltmixed\@:
    bnez        t0, .Ltmixed1\@
    // Ray 0 off the Earth, ray 1 on it.
    GLOW        ft0, ft1, ft2, ft3, ft4, ft5, t3, t4, t5
    sh          t3, TS_GLOW(sp)
    sh          t4, TS_GLOW+2(sp)
    sh          t5, TS_GLOW+4(sp)
    fmv.s       ft0, ft6
    fmv.s       ft1, ft7
    fmv.s       ft2, ft8
    fmv.s       ft3, ft9
    fmv.s       ft4, ft10
    fmv.s       ft5, ft11
    fmv.s       fs3, fs4
    fmv.s       fs5, fs6
    li          ra, 1
    j           .Ltearth\@
.Ltmixed1\@:
    // Ray 0 on, ray 1 off.
    GLOW        ft6, ft7, ft8, ft9, ft10, ft11, t3, t4, t5
    sh          t3, TS_GLOW(sp)
    sh          t4, TS_GLOW+2(sp)
    sh          t5, TS_GLOW+4(sp)
    fmv.s       ft6, ft0
    fmv.s       ft7, ft1
    fmv.s       ft8, ft2
    fmv.s       ft9, ft3
    fmv.s       ft10, ft4
    fmv.s       ft11, ft5
    fmv.s       fs4, fs3
    fmv.s       fs6, fs5
    li          ra, 2
    j           .Ltearth\@

    .size   \name, .-\name
.endm

SHADETEX globe_shade_tex_fpu, 0, 0
SHADETEX globe_shade_texc_fpu, 1, 0
SHADETEX globe_shade_texs_fpu, 1, 1


// ---------------------------------------------------------------------------------------------
// void globe_line_fpu(const LineSpan* l);
//
// lineSpanC: a line's pixels, column by column (row by row when steep). The columns outside
// the frame's columns or the band's rows are cut from [i0, i1) first, and each column's pixels
// j to those inside (the C tests each pixel; the others are never drawn either way). floor is
// fcvt.w.s rounding down, the same integer as the C's (int)std::floor for any value in int's
// range; j + 1 and i are kept as exact floats. The blend is blend565 in 32-bit registers, with
// the frame's byte order undone before and redone after as the C's enc() does.
//
// That loop, pixel by pixel as the C, draws a frame kept high byte first, and any line whose y0,
// xoff or slope is infinite or NaN or whose hw or alpha32 is negative, infinite or NaN (none of
// them are drawn on the Tab5). Every other line goes the pipelined way (.Lfast0/.Lfast1, at the
// end): a column's pixels, two or three as a line of a pixel or two across has, all worked out
// at once, and the next column's set-up done under this column's blends - its long chain of
// float results filled with them. The other roads it takes to the C's values, each the same:
//   - The clamps come before the floor: floor(max(top, lo)) is max(floor(top), lo) and
//     floor(min(bot, last)) is min(floor(bot), last), floor being monotonic and lo, last exact
//     integers (top and bot are never NaN here: y0, xoff, slope finite, hw finite).
//   - The first pixel's fmax(top, j0) is max(top, lo) itself (top when top >= lo, as j0 =
//     floor(top) <= top; lo = j0 otherwise); the last pixel's fmin(bot, j1 + 1) is min(bot,
//     last + 1) (bot when floor(bot) <= last, else j1 + 1 = last + 1 <= bot). In a column of two
//     pixels or more, the first's fmin(bot, j0 + 1) is j0 + 1 (<= j1 <= bot) and the last's
//     fmax(top, j1) is j1 (>= j0 + 1 > top); a column of one has cov = min(bot, last + 1) -
//     max(top, lo).
//   - The pixels between those two have cov = (j + 1) - j = 1 exactly, so a = (int)(alpha32 +
//     0.5) for all of them, worked out once (the same fmadd with cov = 1). As cov <= 1 and alpha32
//     >= 0, no pixel of the line has a larger a: when it is 0, nothing is drawn (the loop above
//     finds that), and when it is 31 or less no pixel's a reaches 32.
//   - a is clamped to 32 before the conversion (fmin, float) in .Lfast1, the copy for lines whose
//     inside pixels have a = 32; blend565 at 32 gives the colour itself for every pixel and
//     colour (tested over all 2^32 pairs), so a >= 32 needs no branch. .Lfast0, for the rest,
//     leaves the fmin out: there it changes nothing.
//   - The C's cov > 0: here cov is finite (-1 to 1) and alpha32 >= 0, so cov <= 0 means cov
//     alpha32 + 0.5 <= 0.5 and a = 0, a pixel left alone either way.
//   - Each column's kind is two unsigned compares: (j1 - j0 - 1) < ok, two pixels (.Lb2), and
//     < 2 ok, three (.Lb3), with ok 1 only when both end pixels have a >= 1 (their floats >= 1)
//     and the column is before i1 (i1 - i >= 1); anything else goes to .Lfgen, which tests each
//     case. j1 - j0 wraps round for some columns with nothing in them, but never to 1 or 2 with
//     hw >= 0 (top <= bot): that takes j0 near 2^31 and j1 near -2^31.
//   - The columns with pixels are one run: a column has them just when bot >= lo and top <
//     last + 1, and yc is monotonic in i (one rounding of a linear function of xi, itself i +
//     xoff rounded), top and bot with it. So a column with nothing in it after one with pixels
//     ends the line, and only the run before the first one is skipped column by column.
//   - An end pixel at a = 0 that .Lfgen hands to .Lb2x is swapped for an inside pixel, or for a
//     dummy on the stack, which is blended and written instead: no pixel the C leaves alone is
//     written, and none read outside the band's rows and the frame's columns.
//   - A pixel's spread (p | p << 16) is p * 0x10001 (p < 2^16: the two copies' bits never meet).
// ---------------------------------------------------------------------------------------------
.equ L_px, 0
.equ L_stride, 4
.equ L_w, 8
.equ L_ylo, 12
.equ L_yhi, 16
.equ L_i0, 20
.equ L_i1, 24
.equ L_y0, 28
.equ L_xoff, 32
.equ L_slope, 36
.equ L_hw, 40
.equ L_alpha32, 44
.equ L_colour, 48
.equ L_swap, 50
.equ L_steep, 51

    .align  2
    .global globe_line_fpu
    .type   globe_line_fpu, @function
globe_line_fpu:
    lw      a1, L_i0(a0)
    lw      a2, L_i1(a0)
    lbu     t0, L_steep(a0)
    lw      t1, L_ylo(a0)
    lw      t3, L_yhi(a0)
    lw      t2, L_w(a0)
    lw      a3, L_px(a0)
    lw      a5, L_stride(a0)
    slli    a5, a5, 1                   // a row, in bytes
    beqz    t0, 1f
    mv      a4, a5                      // steep: i the row, j the column
    li      a5, 2
    li      a6, 0                       // j in [0, w)
    mv      a7, t2
    mv      t4, t1                      // i in [ylo, yhi)
    mv      t0, t3
    j       2f
1:
    li      a4, 2                       // i the column, j the row
    mv      a6, t1                      // j in [ylo, yhi)
    mv      a7, t3
    li      t4, 0                       // i in [0, w)
    mv      t0, t2
2:
    bge     a1, t4, 3f
    mv      a1, t4
3:
    ble     a2, t0, 4f
    mv      a2, t0
4:
    bge     a1, a2, .Lline_ret
    addi    a7, a7, -1                  // the last j drawn
    blt     a7, a6, .Lline_ret
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sw      s1, 8(sp)
    sw      s2, 4(sp)
    mv      s2, a7
    mul     t1, a1, a4
    add     a3, a3, t1                  // the first column's pixel j = 0
    fcvt.s.w ft0, a1                    // i
    flw     ft1, L_xoff(a0)
    flw     ft2, L_slope(a0)
    flw     ft3, L_y0(a0)
    flw     ft4, L_hw(a0)
    flw     ft5, L_alpha32(a0)
    li      t1, 0x3f000000
    fmv.w.x ft6, t1                     // 0.5
    li      t1, 0x3f800000
    fmv.w.x ft7, t1                     // 1
    fmv.w.x ft8, zero
    lhu     t2, L_colour(a0)
    lbu     a7, L_swap(a0)
    li      t4, 0x07E0F81F
    slli    t3, t2, 16
    or      t3, t3, t2
    and     t3, t3, t4                  // the colour spread: blend565's s
    mv      t5, t2                      // the colour as stored
    // The pipelined way (.Lfast) when it can: native byte order, xoff slope y0 finite, hw and
    // alpha32 -0, +0 or positive and finite, and an inside pixel's a not 0 (or none has one).
    li      t6, 0x42000000
    fmv.w.x fa1, t6                     // 32
    fmadd.s fa0, ft7, ft5, ft6          // an inside pixel's: cov 1
    fclass.s t0, ft1
    fclass.s t1, ft2
    fclass.s a0, ft3
    or      t0, t0, t1
    fmin.s  fa0, fa0, fa1
    or      t0, t0, a0
    andi    t0, t0, 0x381               // xoff, slope, y0: no infinity, no NaN
    fcvt.wu.s t6, fa0, rtz              // its a, the line's largest
    fclass.s t1, ft4
    fclass.s a0, ft5
    or      t1, t1, a0
    andi    t1, t1, 0x387               // hw, alpha32: -0, +0, positive and finite only
    or      t0, t0, t1
    seqz    t1, t6
    or      t0, t0, t1
    or      t0, t0, a7
    xori    t1, t6, 32
    seqz    t1, t1                      // that a 32: the copy with the min(., 32)
    or      t1, t1, t0
    beqz    t1, .Lfast0
    beqz    t0, .Lfast1
    beqz    a7, .Lcol                   // otherwise pixel by pixel
    andi    t5, t2, 255
    srli    t2, t2, 8
    slli    t5, t5, 8
    or      t5, t5, t2
.Lcol:
    fadd.s  fa0, ft0, ft1               // i + xoff
    fmadd.s fa0, ft2, fa0, ft3          // yc
    fsub.s  ft9, fa0, ft4               // top
    fadd.s  ft10, fa0, ft4              // bot
    fcvt.w.s t0, ft9, rdn               // j0 = floor(top)
    fcvt.w.s t6, ft10, rdn              // j1
    bge     t0, a6, 5f
    mv      t0, a6                      // from the first j drawn
5:
    ble     t6, s2, 6f
    mv      t6, s2                      // to the last
6:
    blt     t6, t0, .Lcolnext
    mul     t1, t0, a5
    add     t1, t1, a3                  // pixel j0
    fcvt.s.w ft11, t0                   // j
.Lpix:
    fadd.s  fa0, ft11, ft7              // j + 1
    fmin.s  fa1, ft10, fa0
    fmax.s  fa2, ft9, ft11
    fsub.s  fa1, fa1, fa2               // cov
    flt.s   t2, ft8, fa1
    beqz    t2, .Lpnext
    fmadd.s fa1, fa1, ft5, ft6          // cov alpha32 + 0.5
    fcvt.wu.s t2, fa1, rtz              // a
    beqz    t2, .Lpnext
    sltiu   s1, t2, 32
    beqz    s1, .Lfull
    lhu     s0, 0(t1)
    beqz    a7, 7f
    andi    s1, s0, 255                 // to RGB565
    srli    s0, s0, 8
    slli    s1, s1, 8
    or      s0, s0, s1
7:
    slli    s1, s0, 16
    or      s0, s0, s1
    and     s0, s0, t4                  // d
    sub     s1, t3, s0
    mul     s1, s1, t2
    srli    s1, s1, 5
    add     s0, s0, s1
    and     s0, s0, t4
    srli    s1, s0, 16
    or      s0, s0, s1                  // blend565 (bits 0-15)
    beqz    a7, 8f
    andi    s1, s0, 255                 // back to the frame's order: of what lands in
    srli    s0, s0, 8                   // bits 8-15, bits 13-15 are green's low three both
    slli    s1, s1, 8                   // ways (bit 21 of the spread and bit 5), so no mask
    or      s0, s0, s1
8:
    sh      s0, 0(t1)
.Lpnext:
    fmv.s   ft11, fa0
    addi    t0, t0, 1
    add     t1, t1, a5
    bge     t6, t0, .Lpix
.Lcolnext:
    fadd.s  ft0, ft0, ft7
    addi    a1, a1, 1
    add     a3, a3, a4
    blt     a1, a2, .Lcol
.Lline_end:
    lw      s0, 12(sp)
    lw      s1, 8(sp)
    lw      s2, 4(sp)
    addi    sp, sp, 16
.Lline_ret:
    ret
.Lfull:
    sh      t5, 0(t1)
    j       .Lpnext

// The pipelined way (see above). Kept through it:
//   ft0 the column being set up, + 1 once its xi is made (exact)   ft1 xoff  ft2 slope  ft3 y0
//   ft4 hw  ft5 alpha32  ft6 0.5  ft7 1  ft8 32  ft9 lo  ft10 last  ft11 last + 1  fs0 i1 + 1
//   (lo..last: the j drawn)  a3 the column being set up's pixel j = 0  a4 a column on, a5 a
//   pixel on (bytes)  a6 the inside pixels' a  a7 0x10001  t3 t4 the colour spread, its mask
// From a column's set-up to its blends: a1 a2 its first and last pixels' a, t2 its first
// pixel, t0 t1 j0 j1, s2 j1 - j0 - 1, s4 ok, fa3 max(top, lo), fa5 min(bot, last + 1).
// Scratch: t5 t6 s0 s1 s5 s6 (blends), a0 s3 s7, fa0 fa1 fa2 fa4 fa6 fa7. 0(sp) a dummy pixel.
// A column's set-up (ft0 = i, a3 its pixel 0), in the order the bodies interleave it:
//   xi = i + xoff, yc = fma(slope, xi, y0), top = yc - hw, bot = yc + hw (the C's, to the bit);
//   T = max(top, lo), B = min(bot, last), Bh = min(bot, last + 1); j0 = floor(T), j1 = floor(B);
//   cf = (j0 + 1) - T and cl = Bh - j1, the end pixels' cov (two pixels or more); their a, each
//   fcvt.wu(min(fma(cov, alpha32, 0.5), 32)), the min in .Lfast1 only; VAL = i1 - i; ok =
//   min(af, al, VAL) >= 1; then its kind (LKIND). Two copies of all this (LINEFAST 0 and 1).

// blend565 at a (1..32) of the pixel at p, stored: the general column code's. The spread
// (p | p << 16) is p * 0x10001 (p < 2^16: no bits meet), as in the bodies.
.macro LBLEND p, a
    lhu     t5, 0(\p)
    mul     t5, t5, a7
    and     t5, t5, t4                  // d
    sub     t6, t3, t5
    mul     t6, t6, \a
    srli    t6, t6, 5
    add     t5, t5, t6
    and     t5, t5, t4
    srli    t6, t5, 16
    or      t5, t5, t6
    sh      t5, 0(\p)
.endm

// The column kind's branches, after each set-up.
.macro LKIND c
    bltu    s2, s4, .Lb2_\c
    add     s3, s4, s4
    bltu    s2, s3, .Lb3_\c
.endm

.macro LINEFAST c
// From the line's set-up above (fa1 32, t6 the inside pixels' a): the constants, under the first
// column's set-up.
.Lfast\c:
    fadd.s  fa0, ft0, ft1               // xi
    fmv.s   ft8, fa1                    // 32 (the loop above's 0 isn't wanted here)
    fcvt.s.w ft9, a6                    // lo
    fcvt.s.w ft10, s2                   // last
    addi    sp, sp, -32
    fmadd.s fa0, ft2, fa0, ft3          // yc
    fsw     fs0, 8(sp)                  // (saved before it is written)
    addi    t1, s2, 1
    fcvt.s.w ft11, t1                   // last + 1
    fadd.s  ft0, ft0, ft7
    addi    t1, a2, 1
    fsub.s  fa1, fa0, ft4               // top
    fadd.s  fa2, fa0, ft4               // bot
    fcvt.s.w fs0, t1                    // i1 + 1
    sw      s3, 28(sp)
    sw      s4, 24(sp)
    fmax.s  fa3, fa1, ft9               // T
    fmin.s  fa4, fa2, ft10              // B
    fcvt.w.s t0, fa3, rdn               // j0
    fmin.s  fa5, fa2, ft11              // Bh
    fcvt.w.s t1, fa4, rdn               // j1
    sw      s5, 20(sp)
    sw      s6, 16(sp)
    addi    s3, t0, 1
    fcvt.s.w fa7, s3                    // j0 + 1
    fcvt.s.w fa6, t1                    // j1
    sub     s2, t1, s3                  // j1 - j0 - 1
    mul     s3, t0, a5
    sw      s7, 12(sp)
    fsub.s  fa7, fa7, fa3               // cf
    fsub.s  fa6, fa5, fa6               // cl
    fsub.s  fa0, fs0, ft0               // VAL
    add     t2, s3, a3                  // the first pixel
    add     a3, a3, a4
    fmadd.s fa7, fa7, ft5, ft6
    fmadd.s fa6, fa6, ft5, ft6
    mv      a6, t6
.if \c
    fmin.s  fa7, fa7, ft8
    fmin.s  fa6, fa6, ft8
.endif
    lui     a7, 0x10
    fmin.s  fa4, fa7, fa0
    fcvt.wu.s a1, fa7, rtz              // first's a
    fmin.s  fa4, fa4, fa6
    fcvt.wu.s a2, fa6, rtz              // last's
    addi    a7, a7, 1                   // 0x10001
    fle.s   s4, ft7, fa4                // ok
    LKIND   \c
    blt     t1, t0, .Lfg_skip\c         // nothing in the first column: on to the first that has
    j       .Lfgen\c

// Two pixels: this column's j0 and j0 + 1 (a1, a2 >= 1), under the next column's set-up.
.Lb2_\c:
    add     a0, t2, a5                  // the last
.Lb2x\c:                                // (from .Lfgen: any two pixels, t2 and a0 at a1 and a2)
    fadd.s  fa0, ft0, ft1               // next: xi
    lhu     t5, 0(t2)                   // first
    lhu     s0, 0(a0)
    fadd.s  ft0, ft0, ft7
    fmadd.s fa0, ft2, fa0, ft3          // yc
    mul     t5, t5, a7
    mul     s0, s0, a7
    fsub.s  fa1, fa0, ft4               // top
    fadd.s  fa2, fa0, ft4               // bot
    and     t5, t5, t4                  // first's d
    and     s0, s0, t4                  // last's
    fmax.s  fa3, fa1, ft9               // T
    fmin.s  fa4, fa2, ft10              // B
    fcvt.w.s t0, fa3, rdn               // j0
    fcvt.w.s t1, fa4, rdn               // j1
    fmin.s  fa5, fa2, ft11              // Bh
    sub     t6, t3, t5
    addi    s3, t0, 1
    fcvt.s.w fa7, s3                    // j0 + 1
    fcvt.s.w fa6, t1                    // j1
    sub     s2, t1, s3                  // j1 - j0 - 1
    sub     s1, t3, s0
    fsub.s  fa7, fa7, fa3               // cf
    fsub.s  fa6, fa5, fa6               // cl
    fsub.s  fa0, fs0, ft0               // VAL
    mul     s3, t0, a5
    mul     t6, t6, a1                  // this column's a: read before the next's comes
    mul     s1, s1, a2
    fmadd.s fa7, fa7, ft5, ft6
    fmadd.s fa6, fa6, ft5, ft6
    srli    t6, t6, 5
    srli    s1, s1, 5
.if \c
    fmin.s  fa7, fa7, ft8
    fmin.s  fa6, fa6, ft8
.endif
    add     t5, t5, t6
    fmin.s  fa4, fa7, fa0
    fcvt.wu.s a1, fa7, rtz              // next: first's a
    add     s0, s0, s1
    fmin.s  fa4, fa4, fa6
    fcvt.wu.s a2, fa6, rtz              // last's
    and     t5, t5, t4
    and     s0, s0, t4
    fle.s   s4, ft7, fa4                // ok
    srli    t6, t5, 16
    srli    s1, s0, 16
    or      t5, t5, t6
    or      s0, s0, s1
    sh      t5, 0(t2)
    add     t2, s3, a3                  // next: its first pixel
    sh      s0, 0(a0)
    add     a3, a3, a4
    LKIND   \c
// Any other column, case by case: past the end, nothing in it, one pixel, an end pixel at a = 0,
// more than one pixel between the ends. Whatever it has to draw goes to .Lb2x as two pixels
// (the inside ones beyond those first, one by one), a dummy where there is no other: their
// blends under the next column's set-up. Only the first column (above) and the one after a run
// with nothing in it (.Lfg_skip) come here with no column with pixels before them, and those
// two have pixels or are past i1; so a column with nothing in it here ends the line: the
// columns with pixels are one run, as a column has them just when bot >= lo and top < last + 1,
// and yc is monotonic in i (one rounding of a linear function of xi, itself rounded from i
// + xoff), top and bot with it.
.Lfgen\c:
    feq.s   s3, ft0, fs0                // past i1
    slt     s5, t1, t0                  // nothing in it
    or      s3, s3, s5
    bnez    s3, .Lfdone
    bltz    s2, .Lfg_one\c              // one pixel
    mul     a0, s2, a5
    add     s7, t2, a5                  // the first inside pixel
    add     a0, a0, s7                  // the last: (j1 - j0) on
    mv      s3, a0                      // the inside pixels end there
    bnez    a1, 1f
    beq     s7, s3, 0f
    mv      t2, s7                      // the first at a = 0: the first inside pixel instead
    mv      a1, a6
    add     s7, s7, a5
    j       1f
0:
    mv      t2, sp                      // or the dummy
1:
    bnez    a2, 3f
    beq     s7, s3, 2f
    sub     s3, s3, a5                  // the last at 0: the last inside pixel instead
    mv      a0, s3
    mv      a2, a6
    j       3f
2:
    mv      a0, sp
3:
    beq     s7, s3, .Lb2x\c
4:
    LBLEND  s7, a6                      // inside pixels left over, one by one
    add     s7, s7, a5
    bne     s7, s3, 4b
    j       .Lb2x\c
// A column of one pixel: cov = min(bot, last + 1) - max(top, lo).
.Lfg_one\c:
    fsub.s  fa7, fa5, fa3
    fmadd.s fa7, fa7, ft5, ft6
    fmin.s  fa7, fa7, ft8
    fcvt.wu.s a1, fa7, rtz
    mv      a0, sp
    bnez    a1, .Lb2x\c
    mv      t2, sp                      // a = 0: two dummies
    j       .Lb2x\c

// Three pixels: j0, j0 + 1 (at the inside pixels' a6) and j0 + 2, as .Lb2 with the middle one.
.Lb3_\c:
    fadd.s  fa0, ft0, ft1               // next: xi
    lhu     t5, 0(t2)                   // first
    add     s7, t2, a5
    add     a0, s7, a5
    lhu     s5, 0(s7)                   // middle
    lhu     s0, 0(a0)                   // last
    fmadd.s fa0, ft2, fa0, ft3          // yc
    mul     t5, t5, a7
    mul     s5, s5, a7
    mul     s0, s0, a7
    fsub.s  fa1, fa0, ft4               // top
    fadd.s  fa2, fa0, ft4               // bot
    fadd.s  ft0, ft0, ft7
    and     t5, t5, t4                  // first's d
    and     s5, s5, t4                  // middle's
    and     s0, s0, t4                  // last's
    fmax.s  fa3, fa1, ft9               // T
    fmin.s  fa4, fa2, ft10              // B
    fcvt.w.s t0, fa3, rdn               // j0
    fcvt.w.s t1, fa4, rdn               // j1
    fmin.s  fa5, fa2, ft11              // Bh
    sub     t6, t3, t5
    addi    s3, t0, 1
    fcvt.s.w fa7, s3                    // j0 + 1
    fcvt.s.w fa6, t1                    // j1
    sub     s2, t1, s3                  // j1 - j0 - 1
    sub     s1, t3, s0
    fsub.s  fa7, fa7, fa3               // cf
    fsub.s  fa6, fa5, fa6               // cl
    fsub.s  fa0, fs0, ft0               // VAL
    mul     s3, t0, a5
    mul     t6, t6, a1                  // this column's a: read before the next's comes
    mul     s1, s1, a2
    fmadd.s fa7, fa7, ft5, ft6
    fmadd.s fa6, fa6, ft5, ft6
    sub     s6, t3, s5
    srli    t6, t6, 5
    srli    s1, s1, 5
.if \c
    fmin.s  fa7, fa7, ft8
    fmin.s  fa6, fa6, ft8
.endif
    mul     s6, s6, a6
    add     t5, t5, t6
    fmin.s  fa4, fa7, fa0
    fcvt.wu.s a1, fa7, rtz              // next: first's a
    add     s0, s0, s1
    fmin.s  fa4, fa4, fa6
    fcvt.wu.s a2, fa6, rtz              // last's
    srli    s6, s6, 5
    and     t5, t5, t4
    and     s0, s0, t4
    fle.s   s4, ft7, fa4                // ok
    add     s5, s5, s6
    srli    t6, t5, 16
    srli    s1, s0, 16
    and     s5, s5, t4
    or      t5, t5, t6
    or      s0, s0, s1
    srli    s6, s5, 16
    sh      t5, 0(t2)
    or      s5, s5, s6
    add     t2, s3, a3                  // next: its first pixel
    sh      s0, 0(a0)
    add     a3, a3, a4
    sh      s5, 0(s7)
    LKIND   \c
    j       .Lfgen\c

// After a first column with nothing in it: the next ones' set-up only as far as j0, j1 (a3 a
// column ahead) while they have nothing either and are before i1, then the rest of it.
.Lfg_skip\c:
    fadd.s  fa0, ft0, ft1               // xi
    fadd.s  ft0, ft0, ft7
    fmadd.s fa0, ft2, fa0, ft3          // yc
    fsub.s  fa1, fa0, ft4               // top
    fadd.s  fa2, fa0, ft4               // bot
    flt.s   s4, ft0, fs0                // before i1
    fmax.s  fa3, fa1, ft9               // T
    fmin.s  fa4, fa2, ft10              // B
    fcvt.w.s t0, fa3, rdn               // j0
    fmin.s  fa5, fa2, ft11              // Bh
    fcvt.w.s t1, fa4, rdn               // j1
    fsub.s  fa0, fs0, ft0               // VAL
    add     a3, a3, a4
    slt     s3, t1, t0                  // nothing in it
    and     s3, s3, s4
    bnez    s3, .Lfg_skip\c
    sub     t2, a3, a4                  // its pixel 0
    addi    s3, t0, 1
    fcvt.s.w fa7, s3                    // j0 + 1
    sub     s2, t1, s3                  // j1 - j0 - 1
    fcvt.s.w fa6, t1                    // j1
    mul     s3, t0, a5
    fsub.s  fa7, fa7, fa3               // cf
    fsub.s  fa6, fa5, fa6               // cl
    add     t2, t2, s3                  // its first pixel
    fmadd.s fa7, fa7, ft5, ft6
    fmadd.s fa6, fa6, ft5, ft6
.if \c
    fmin.s  fa7, fa7, ft8
    fmin.s  fa6, fa6, ft8
.endif
    fmin.s  fa4, fa7, fa0
    fcvt.wu.s a1, fa7, rtz              // first's a
    fmin.s  fa4, fa4, fa6
    fcvt.wu.s a2, fa6, rtz              // last's
    fle.s   s4, ft7, fa4                // ok
    LKIND   \c
    j       .Lfgen\c
.endm

    LINEFAST 0
    LINEFAST 1

.Lfdone:
    lw      s3, 28(sp)
    lw      s4, 24(sp)
    lw      s5, 20(sp)
    lw      s6, 16(sp)
    lw      s7, 12(sp)
    flw     fs0, 8(sp)
    lw      s0, 44(sp)
    lw      s1, 40(sp)
    lw      s2, 36(sp)
    addi    sp, sp, 48
    ret
    .size   globe_line_fpu, .-globe_line_fpu

#endif
