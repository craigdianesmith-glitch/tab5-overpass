// The pass search's hot path (fast_orbit.cpp) in RV32 assembly for the ESP32-P4: FastOrbit::
// positionFrom (SGP4's near-Earth model in float) and FastSky::elevation. Built with
// -DASTRO_ASM; fast_orbit.cpp calls these unless astro::useAsm is false, and keeps the C as
// their twin and reference. tools/astro_asm_check runs both under qemu and compares them bit
// for bit.
//
// Bit for bit by construction: every operation here is one of the C's, in the C's order, with
// the same roundings. The C (fast_orbit.cpp, fast_math.h) spells out each fused multiply-add
// (fmaF) and leaves no product feeding an addition, so the compiler can't contract it either
// way and -ffp-contract doesn't matter; each fmaF is one fmadd/fmsub/fnmsub here (negating an
// operand is exact, so fmaF(-a, b, c) = fnmsub(a, b, c)), each sqrtf/division one fsqrt/fdiv
// (IEEE, correctly rounded, as the C's). The few places that aren't one instruction for one:
// - fastSinCos's quadrant (switch (k & 3)) is a branch-free swap and sign flips of the two
//   polynomials' bits: the same values, signs of zero and NaNs included.
// - floorF (a truncation and a fix-up in the C) is fcvt.w.s with round-down: the same for
//   every float on the P4 (whose conversions saturate), out of range and NaN included.
// - the eccentricity's clamp (two ifs in the C) is fmax/fmin: e is never NaN there.
// What's left is scheduling: the angles' three wraps, the full model's sin(M) and sin/cos of
// the argument of perigee, and the orientation's sin/cos of the inclination and the argument
// of latitude's correction run side by side, so one's latency hides the other's; the
// polynomial constants stay in registers (ft0-ft11) throughout.
//
// ABI: ilp32f. fs0-fs11 are saved where used; ft*, fa*, t*, a* are scratch. No hardware
// loops (esp.lp.*: they corrupted results on this chip); the one loop is addi/bne.

#if defined(__riscv) && defined(ASTRO_ASM)

// FastOrbitConsts (fast_orbit.h; fast_orbit.cpp static_asserts the offsets).
.equ FO_TS0,         0
.equ FO_TWOTS0,      4
.equ FO_STARTM,      8
.equ FO_STARTW,      12
.equ FO_STARTRAAN,   16
.equ FO_MDOT,        20
.equ FO_WDOT,        24
.equ FO_RAANDOT,     28
.equ FO_RAANDRAG,    32
.equ FO_C1,          36
.equ FO_D2,          40
.equ FO_D3,          44
.equ FO_D4,          48
.equ FO_BSTARC4,     52
.equ FO_T2,          56
.equ FO_T3,          60
.equ FO_T4,          64
.equ FO_T5,          68
.equ FO_A0,          72
.equ FO_E0,          76
.equ FO_N0,          80
.equ FO_ETA,         84
.equ FO_OMGCOEF,     88
.equ FO_XMCOEF,      92
.equ FO_NEGDELM0,    96
.equ FO_BSTARC5,     100
.equ FO_SINM0,       104
.equ FO_XLCOEF,      108
.equ FO_AYCOEF,      112
.equ FO_INC,         116
.equ FO_X3THM1X15,   120
.equ FO_SINSQIX05,   124
.equ FO_X7THM1XM025, 128
.equ FO_COSI0X15,    132
.equ FO_COSSINI0X15, 136
.equ FO_SIMPLE,      140

// FastSkyConsts.
.equ FS_GMST0, 0
.equ FS_ROT,   4
.equ FS_NOBSX, 8
.equ FS_NOBSY, 12
.equ FS_NOBSZ, 16
.equ FS_E0,    20
.equ FS_E1,    24
.equ FS_N0,    28
.equ FS_N1,    32
.equ FS_N2,    36
.equ FS_U0,    40
.equ FS_U1,    44
.equ FS_U2,    48

// The constants: the C's literals, as their float bits. The first twelve are fastSinCos's,
// loaded into ft0-ft11 in this order.
.equ KC_INV2PI,  48
.equ KC_TWOPI,   52
.equ KC_ENEG,    56
.equ KC_EMIN,    60
.equ KC_EMAX,    64
.equ KC_KEPS,    68
.equ KC_LIM,     72
.equ KC_CK2,     76
.equ KC_XKMPER,  80
.equ KC_AS0,     84
.equ KC_AS1,     88
.equ KC_AS2,     92
.equ KC_AS3,     96
.equ KC_AS4,     100
.equ KC_PIO2,    104
.equ KC_TWO,     108
.equ KC_RAD2DEG, 112

    .section .rodata.astro_kc, "a"
    .align  4
astro_kc:
    .word   0x3f22f983      // ft0  2/pi            fastSinCos
    .word   0x3f000000      // ft1  0.5
    .word   0x3fc90fdb      // ft2  pi/2, part A    0x1.921fb6p+0
    .word   0xb33bbd2e      // ft3  part B          -0x1.777a5cp-25
    .word   0x00000000      // ft4  (unused)
    .word   0xb94ca1f9      // ft5  sin z^3 coef    -1.9515295891e-4
    .word   0x3c08839e      // ft6  sin z^2 coef    8.3321608736e-3
    .word   0xbe2aaaa3      // ft7  sin z coef      -1.6666654611e-1
    .word   0x37ccf5ce      // ft8  cos z^4 coef    2.443315711809948e-5
    .word   0xbab6061a      // ft9  cos z^3 coef    -1.388731625493765e-3
    .word   0x3d2aaaa5      // ft10 cos z^2 coef    4.166664568298827e-2
    .word   0x3f800000      // ft11 1
    .word   0x3e22f983      // 1/(2 pi)             wrapTwoPi
    .word   0x40c90fdb      // 2 pi
    .word   0xba83126f      // -0.001               eccentricity's floor
    .word   0x358637bd      // 1e-6                 its clamp
    .word   0x3f7fffef      // 1 - 1e-6
    .word   0x358637bd      // 1e-6                 Kepler's tolerance
    .word   0x3fa00000      // 1.25                 Kepler's first step's limit
    .word   0x3a0de691      // CK2                  (float) libsgp4::kCK2
    .word   0x45c75114      // XKMPER               (float) libsgp4::kXKMPER
    .word   0x3d2cb352      // asin z^4 coef        4.2163199048e-2   fastAsin
    .word   0x3cc617e3      // asin z^3 coef        2.4181311049e-2
    .word   0x3d3a3ec7      // asin z^2 coef        4.5470025998e-2
    .word   0x3d9980f6      // asin z coef          7.4953002686e-2
    .word   0x3e2aaae4      // asin 1 coef          1.6666752422e-1
    .word   0x3fc90fdb      // pi/2
    .word   0x40000000      // 2
    .word   0x42652ee1      // 180/pi               (float) (1.0 / kDeg)

    .text

// fastSinCos(x) -> s, c. Needs ft0-ft11 (the constants above) and a3 = 0x80000000.
// FP scratch: r z p q zr zz h; integer scratch: k m sgs ta tb tx. s and c may be any of
// r z p q zr zz h (they're written last); x is kept.
//   k = lrint(x 2/pi) (fcvt.w.s in the dynamic rounding mode, as the C's lrintf);
//   r = (x - k A) - k B, each in one rounding;
//   sr = r + (S1 z^2 + S2 z + S3)(z r), cr = (1 - z/2) + (C1 z^2 + C2 z + C3) z^2 (z = r^2);
//   odd k swaps them, bit 1 of k negates s, bit 1 of k + 1 negates c.
.macro SINCOS x, s, c, r, z, p, q, zr, zz, h, k, m, sgs, ta, tb, tx
    fmul.s    \h, \x, ft0
    fcvt.w.s  \k, \h
    fcvt.s.w  \h, \k
    andi      \m, \k, 1
    slli      \sgs, \k, 30
    addi      \k, \k, 1
    fnmsub.s  \r, \h, ft2, \x
    neg       \m, \m
    slli      \k, \k, 30
    and       \sgs, \sgs, a3
    and       \k, \k, a3
    fnmsub.s  \r, \h, ft3, \r
    fmul.s    \z, \r, \r
    fmadd.s   \p, ft5, \z, ft6
    fmadd.s   \q, ft8, \z, ft9
    fmul.s    \zr, \z, \r
    fmul.s    \zz, \z, \z
    fnmsub.s  \h, ft1, \z, ft11
    fmadd.s   \p, \p, \z, ft7
    fmadd.s   \q, \q, \z, ft10
    fmadd.s   \p, \p, \zr, \r
    fmadd.s   \q, \q, \zz, \h
    fmv.x.w   \ta, \p
    fmv.x.w   \tb, \q
    xor       \tx, \ta, \tb
    and       \tx, \tx, \m
    xor       \ta, \ta, \tx
    xor       \tb, \tb, \tx
    xor       \ta, \ta, \sgs
    xor       \tb, \tb, \k
    fmv.w.x   \s, \ta
    fmv.w.x   \c, \tb
.endm

// Two fastSinCos side by side, the second's instructions between the first's. Each has its
// own FP scratch (s1, c1 among the first's; s2, c2 among the second's) and k, m, sgs; ta, tb,
// tx are shared (the two finish one after the other).
.macro SINCOS2 x1, s1, c1, r1, z1, p1, q1, zr1, zz1, h1, k1, m1, g1, x2, s2, c2, r2, z2, p2, q2, zr2, zz2, h2, k2, m2, g2, ta, tb, tx
    fmul.s    \h1, \x1, ft0
    fmul.s    \h2, \x2, ft0
    fcvt.w.s  \k1, \h1
    fcvt.w.s  \k2, \h2
    fcvt.s.w  \h1, \k1
    fcvt.s.w  \h2, \k2
    andi      \m1, \k1, 1
    andi      \m2, \k2, 1
    fnmsub.s  \r1, \h1, ft2, \x1
    fnmsub.s  \r2, \h2, ft2, \x2
    slli      \g1, \k1, 30
    slli      \g2, \k2, 30
    addi      \k1, \k1, 1
    addi      \k2, \k2, 1
    fnmsub.s  \r1, \h1, ft3, \r1
    fnmsub.s  \r2, \h2, ft3, \r2
    neg       \m1, \m1
    neg       \m2, \m2
    slli      \k1, \k1, 30
    slli      \k2, \k2, 30
    and       \g1, \g1, a3
    and       \g2, \g2, a3
    and       \k1, \k1, a3
    and       \k2, \k2, a3
    fmul.s    \z1, \r1, \r1
    fmul.s    \z2, \r2, \r2
    fmadd.s   \p1, ft5, \z1, ft6
    fmadd.s   \p2, ft5, \z2, ft6
    fmadd.s   \q1, ft8, \z1, ft9
    fmadd.s   \q2, ft8, \z2, ft9
    fmul.s    \zr1, \z1, \r1
    fmul.s    \zr2, \z2, \r2
    fmul.s    \zz1, \z1, \z1
    fmul.s    \zz2, \z2, \z2
    fnmsub.s  \h1, ft1, \z1, ft11
    fnmsub.s  \h2, ft1, \z2, ft11
    fmadd.s   \p1, \p1, \z1, ft7
    fmadd.s   \p2, \p2, \z2, ft7
    fmadd.s   \q1, \q1, \z1, ft10
    fmadd.s   \q2, \q2, \z2, ft10
    fmadd.s   \p1, \p1, \zr1, \r1
    fmadd.s   \p2, \p2, \zr2, \r2
    fmadd.s   \q1, \q1, \zz1, \h1
    fmadd.s   \q2, \q2, \zz2, \h2
    fmv.x.w   \ta, \p1
    fmv.x.w   \tb, \q1
    xor       \tx, \ta, \tb
    and       \tx, \tx, \m1
    xor       \ta, \ta, \tx
    xor       \tb, \tb, \tx
    xor       \ta, \ta, \g1
    xor       \tb, \tb, \k1
    fmv.w.x   \s1, \ta
    fmv.w.x   \c1, \tb
    fmv.x.w   \ta, \p2
    fmv.x.w   \tb, \q2
    xor       \tx, \ta, \tb
    and       \tx, \tx, \m2
    xor       \ta, \ta, \tx
    xor       \tb, \tb, \tx
    xor       \ta, \ta, \g2
    xor       \tb, \tb, \k2
    fmv.w.x   \s2, \ta
    fmv.w.x   \c2, \tb
.endm

// One evaluation of Kepler's equation at fs1 = epw (u in fs6, eCosW fs9, eSinW fs10, 1e-6 in
// fs0): fs7/fs8 = sin/cos E, fa4 = e cos E, fa5 = e sin E, fa0 = f, fa1 = 1 - e cos E, t0 set
// when |f| < 1e-6.
.macro KEPLER_EVAL
    fsub.s  fa0, fs6, fs1               // u - epw
    SINCOS  fs1, fs7, fs8, fa1, fa2, fa3, fa4, fa5, fa6, fa7, t0, t1, t2, t3, t4, t5
    fmul.s  fa2, fs10, fs7              // eSinW sinE
    fmul.s  fa3, fs9, fs7               // eCosW sinE
    fmadd.s fa4, fs9, fs8, fa2          // eCosE
    fnmsub.s fa5, fs10, fs8, fa3        // eSinE
    fadd.s  fa0, fa0, fa5               // f = (u - epw) + eSinE
    fsub.s  fa1, ft11, fa4              // fdot = 1 - eCosE
    fabs.s  fa2, fa0
    flt.s   t0, fa2, fs0
.endm

// ---------------------------------------------------------------------------------------------
// int astro_propagate_f(const FastOrbitConsts* k, float dt, float out[3])
//
// FastOrbit::positionFrom(dt): 1 with out[] the TEME position (km), or 0 with out[] untouched.
// a0 = k, fa0 = dt, a1 = out; a2 = the constants, a3 = 0x80000000, a4 Kepler's count.
    .align  2
    .globl  astro_propagate_f
    .type   astro_propagate_f, @function
astro_propagate_f:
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
    lla     a2, astro_kc
    lui     a3, 0x80000

    // The growing angles since startAt(), wrapped: fs0 = ts, fs1 = M, fs2 = w, fs3 = node.
    flw     fa1, FO_TS0(a0)
    flw     fa2, FO_MDOT(a0)
    flw     fa3, FO_STARTM(a0)
    flw     fa4, FO_WDOT(a0)
    flw     fa5, FO_STARTW(a0)
    flw     fa6, FO_RAANDOT(a0)
    flw     fa7, FO_STARTRAAN(a0)
    flw     fs6, FO_RAANDRAG(a0)
    flw     fs7, FO_TWOTS0(a0)
    flw     fs8, KC_INV2PI(a2)
    flw     fs9, KC_TWOPI(a2)
    fmadd.s fs1, fa2, fa0, fa3          // mDot dt + startM
    fmadd.s fs2, fa4, fa0, fa5          // wDot dt + startW
    fmadd.s fa7, fa6, fa0, fa7          // raanDot dt + startRaan
    fmul.s  fs6, fs6, fa0               // raanDrag dt
    fadd.s  fs7, fs7, fa0               // 2 ts0 + dt
    fadd.s  fs0, fa1, fa0               // ts = ts0 + dt
    flw     ft0, 0(a2)
    fmul.s  fa2, fs1, fs8
    fmul.s  fa4, fs2, fs8
    fmadd.s fs3, fs6, fs7, fa7          // node: raanDrag dt (2 ts0 + dt) + ...
    flw     ft1, 4(a2)
    fcvt.w.s t0, fa2, rdn
    fcvt.w.s t1, fa4, rdn
    fmul.s  fa6, fs3, fs8
    flw     ft2, 8(a2)
    fcvt.s.w fa2, t0
    fcvt.s.w fa4, t1
    fcvt.w.s t2, fa6, rdn
    flw     ft3, 12(a2)
    fnmsub.s fs1, fa2, fs9, fs1         // M wrapped
    fnmsub.s fs2, fa4, fs9, fs2         // w wrapped
    fcvt.s.w fa6, t2
    flw     ft5, 20(a2)
    fnmsub.s fs3, fa6, fs9, fs3         // node wrapped
    flw     ft6, 24(a2)
    flw     ft7, 28(a2)
    flw     ft8, 32(a2)
    flw     ft9, 36(a2)
    flw     ft10, 40(a2)
    flw     ft11, 44(a2)

    // Secular drag: fs4 = e, fs5 = a, fs6 = the mean longitude's drag. Horner's rule both.
    flw     fa1, FO_D4(a0)
    flw     fa2, FO_T5(a0)
    flw     fa3, FO_D3(a0)
    flw     fa4, FO_T4(a0)
    flw     fa5, FO_BSTARC4(a0)
    flw     fa6, FO_E0(a0)
    fmadd.s fa1, fs0, fa1, fa3          // ts d4 + d3
    fmadd.s fa2, fs0, fa2, fa4          // ts t5 + t4
    flw     fa3, FO_D2(a0)
    flw     fa4, FO_T3(a0)
    fnmsub.s fs4, fa5, fs0, fa6         // e = e0 - bstarC4 ts
    fmul.s  fa7, fs0, fs0               // ts^2
    flw     fa5, FO_C1(a0)
    flw     fa6, FO_T2(a0)
    fmadd.s fa1, fs0, fa1, fa3          // ... + d2
    fmadd.s fa2, fs0, fa2, fa4          // ... + t3
    flw     fa3, FO_A0(a0)
    lw      t0, FO_SIMPLE(a0)
    fmadd.s fa1, fs0, fa1, fa5          // ... + c1
    fmadd.s fa2, fs0, fa2, fa6          // ... + t2
    fnmsub.s fa1, fs0, fa1, ft11        // aDrag = 1 - ts (...)
    fmul.s  fs6, fa7, fa2               // lDrag = ts^2 (...)
    fmul.s  fs5, fa3, fa1               // a0 aDrag
    fmul.s  fs5, fs5, fa1               // a = a0 aDrag aDrag
    bnez    t0, .Lsimple

    // The full model: M and w corrected by cos M, e by sin of the corrected M.
    flw     fs7, FO_ETA(a0)
    flw     fs8, FO_XMCOEF(a0)
    flw     fs9, FO_NEGDELM0(a0)
    flw     fs10, FO_OMGCOEF(a0)
    SINCOS  fs1, fa1, fa2, fa1, fa2, fa3, fa4, fa5, fa6, fa7, t0, t1, t2, t3, t4, t5
    fmadd.s fa3, fs7, fa2, ft11         // 1 + eta cos M
    fmul.s  fa4, fa3, fa3
    fmadd.s fa4, fa4, fa3, fs9          // (..)^3 - delM0
    fmul.s  fa4, fs8, fa4               // mCorr = xmCoef (...)
    fmadd.s fa4, fs10, fs0, fa4         // corr = omgCoef ts + mCorr
    fadd.s  fs1, fs1, fa4               // mp = M + corr
    fsub.s  fs2, fs2, fa4               // w -= corr
    SINCOS2 fs1, fa1, fa2, fa1, fa2, fa3, fa4, fa5, fa6, fa7, t0, t1, t2, \
            fs2, fs7, fs8, fs0, fs7, fs8, fs9, fs10, fs11, fa0, t3, t4, t5, t6, a5, a6
    flw     fa3, FO_BSTARC5(a0)
    flw     fa4, FO_SINM0(a0)
    fsub.s  fa1, fa1, fa4               // sin mp - sinM0
    fnmsub.s fs4, fa3, fa1, fs4         // e -= bstarC5 (...)
    j       .Ljoin
.Lsimple:
    SINCOS  fs2, fs7, fs8, fs0, fs7, fs8, fs9, fs10, fs11, fa0, t0, t1, t2, t3, t4, t5
.Ljoin:
    // fs1 = mp, fs2 = w, fs7 = sin w, fs8 = cos w. The mean longitude, e checked and clamped.
    flw     fa1, FO_N0(a0)
    fadd.s  fa2, fs1, fs2               // mp + w
    flw     fa3, KC_ENEG(a2)
    flw     fa4, KC_EMIN(a2)
    flw     fa5, KC_EMAX(a2)
    fadd.s  fa2, fa2, fs3               // + node
    flt.s   t0, fa3, fs4                // e > -0.001
    fmax.s  fs4, fs4, fa4
    beqz    t0, .Lfail
    fmin.s  fs4, fs4, fa5               // e within [1e-6, 1 - 1e-6]
    fmadd.s fs6, fa1, fs6, fa2          // l = n0 lDrag + (...)

    // Long-period periodics: fs9 = e cos w, fs10 = e sin w + .., fs11 = elsq, fs6 = u.
    fnmsub.s fa1, fs4, fs4, ft11        // 1 - e^2
    fmul.s  fs9, fs4, fs8               // eCosW
    fmul.s  fa1, fs5, fa1               // a (1 - e^2)
    flw     fa2, FO_AYCOEF(a0)
    flw     fa3, FO_XLCOEF(a0)
    fdiv.s  fa1, ft11, fa1              // temp11 (the loads below in its shadow)
    flw     fa6, KC_INV2PI(a2)
    flw     fa7, KC_TWOPI(a2)
    flw     fs0, KC_KEPS(a2)
    fmul.s  fa2, fa1, fa2               // temp11 ayCoef
    fmul.s  fa3, fa1, fa3               // temp11 xlCoef
    fmadd.s fs10, fs4, fs7, fa2         // eSinW
    fmadd.s fa3, fa3, fs9, fs6          // lt = l + temp11 xlCoef eCosW
    fmul.s  fa4, fs10, fs10
    fsub.s  fa3, fa3, fs3               // lt - node
    fmadd.s fs11, fs9, fs9, fa4         // elsq
    fmul.s  fa6, fa3, fa6
    fcvt.w.s t0, fa6, rdn
    fcvt.s.w fa6, t0
    flt.s   t1, fs11, ft11              // elsq < 1
    fnmsub.s fs6, fa6, fa7, fa3         // u, wrapped
    beqz    t1, .Lfail
    fsqrt.s fs4, fs11                   // sqrt(elsq), for the first step's limit
    fmv.s   fs1, fs6                    // epw = u

    // Kepler's equation: fs1 = epw, fs2 = the step d, fs7/fs8 = sin/cos E, fa4 = e cos E,
    // fa5 = e sin E. At most ten evaluations; the tenth's step isn't taken. The first
    // (its step limited, in the sqrt's shadow) is apart from the loop.
    KEPLER_EVAL
    bnez    t0, .Lkdone
    fdiv.s  fs2, fa0, fa1               // d = f / fdot, within the limit:
    flw     fa2, KC_LIM(a2)
    li      a4, 1
    fmul.s  fs4, fa2, fs4               // limit = 1.25 sqrt(elsq)
    flt.s   t0, fs4, fs2                // d > limit
    beqz    t0, 1f
    fmv.s   fs2, fs4
    j       2f
1:  fneg.s  fa2, fs4
    flt.s   t0, fs2, fa2                // d < -limit
    beqz    t0, 2f
    fmv.s   fs2, fa2
2:  fadd.s  fs1, fs1, fs2               // epw += d
.Lkepler:
    KEPLER_EVAL
    bnez    t0, .Lkdone
    addi    t1, a4, -9
    beqz    t1, .Lkdone
    fmul.s  fa2, ft1, fa5               // 0.5 eSinE
    fmadd.s fa2, fa2, fs2, fa1          // fdot + 0.5 eSinE d
    addi    a4, a4, 1
    fdiv.s  fs2, fa0, fa2               // d
    fadd.s  fs1, fs1, fs2               // epw += d
    j       .Lkepler

.Lkdone:
    // Short-period periodics. fs5 = a, fs3 = node, fs11 = elsq, fs9/fs10 = eCosW/eSinW.
    fsub.s  fa0, ft11, fs11             // temp21 = 1 - elsq
    fsub.s  fa1, ft11, fa4              // 1 - eCosE
    fmv.w.x fa2, zero
    fmul.s  fa3, fs5, fa0               // pl = a temp21
    fmul.s  fa1, fs5, fa1               // r = a (1 - eCosE)
    fsqrt.s fa6, fa0                    // betal
    fle.s   t0, fa2, fa3                // pl >= 0
    beqz    t0, .Lfail
    fdiv.s  fa2, fs5, fa1               // aOverR = a / r
    fdiv.s  fa7, ft11, fa3              // invPl
    fadd.s  fa0, ft11, fa6              // 1 + betal
    fsub.s  fs0, fs8, fs9               // cosE - eCosW
    fsub.s  fs1, fs7, fs10              // sinE - eSinW
    flw     fa3, KC_CK2(a2)
    fdiv.s  fa0, ft11, fa0              // temp33
    fmul.s  fs2, fa3, fa7               // ck2p = CK2 invPl
    flw     fs7, FO_X3THM1X15(a0)
    flw     fs8, FO_SINSQIX05(a0)
    fmul.s  fs4, fs2, fa7               // ck2p2 = ck2p invPl
    fmul.s  fa0, fa5, fa0               // q = eSinE temp33
    flw     fa7, FO_X7THM1XM025(a0)
    flw     fa4, FO_COSI0X15(a0)
    fmadd.s fs0, fs10, fa0, fs0         // eSinW q + (cosE - eCosW)
    fnmsub.s fs1, fs9, fa0, fs1         // (sinE - eSinW) - eCosW q
    flw     fa5, FO_COSSINI0X15(a0)
    flw     fs9, FO_INC(a0)
    fmul.s  fs0, fa2, fs0               // cosU
    fmul.s  fs1, fa2, fs1               // sinU
    fmul.s  fa6, fs4, fa6               // ck2p2 betal
    fmul.s  fa0, fs2, fs8               // ck2p sinSqI/2
    fmul.s  fa7, fs4, fa7               // ck2p2 (-x7thm1/4)
    fadd.s  fa3, fs1, fs1               // 2 sinU
    fadd.s  fa2, fs0, fs0               // 2 cosU
    fmul.s  fa4, fs4, fa4               // ck2p2 (1.5 cos i0)
    fmul.s  fa5, fs4, fa5               // ck2p2 (1.5 cos i0 sin i0)
    fnmsub.s fa6, fa6, fs7, ft11        // 1 - ck2p2 betal (1.5 x3thm1)
    fmul.s  fa3, fa3, fs0               // sin2u = 2 sinU cosU
    fmsub.s fa2, fa2, fs0, ft11         // cos2u = 2 cosU cosU - 1
    fmul.s  fs2, fa7, fa3               // delta
    fmadd.s fs3, fa4, fa3, fs3          // raanK = node + ...
    fmul.s  fa0, fa0, fa2               // ck2p sinSqI/2 cos2u
    fmadd.s fs4, fa5, fa2, fs9          // incK = inc + ...
    fmadd.s fs5, fa1, fa6, fa0          // rk = r (...) + ...

    // Orientation: fs0/fs1 = cos/sin u, fs5 = rk; delta in fs2, incK in fs4, raanK in fs3.
    SINCOS2 fs2, fa0, fa1, fa0, fa1, fa2, fa3, fa4, fa5, fa6, t0, t1, t2, \
            fs4, fs6, fs7, fa7, fs6, fs7, fs8, fs9, fs10, fs11, t3, t4, t5, t6, a5, a6
    SINCOS  fs3, fs4, fs8, fa2, fa3, fa4, fa5, fa6, fa7, fs2, t0, t1, t2, t3, t4, t5
    // sin/cos: delta fa0/fa1, incK fs6/fs7, raanK fs4/fs8.
    fmul.s  fa2, fs0, fa0               // cosU sinD
    fmul.s  fa3, fs0, fa1               // cosU cosD
    fmul.s  fa4, fs4, fs7               // sinNk cosIk
    fmul.s  fa6, fs8, fs7               // cosNk cosIk
    fmadd.s fa2, fs1, fa1, fa2          // sinUk
    fnmsub.s fa3, fs1, fa0, fa3         // cosUk
    flw     fa0, KC_XKMPER(a2)
    fle.s   t0, ft11, fs5               // rk >= 1 (else decayed)
    fmul.s  fa5, fs8, fa3               // cosNk cosUk
    fmul.s  fa7, fs4, fa3               // sinNk cosUk
    fmul.s  fa1, fs6, fa2               // uz = sinIk sinUk
    fmul.s  fa0, fs5, fa0               // rk XKMPER
    fnmsub.s fa4, fa4, fa2, fa5         // ux
    fmadd.s fa6, fa6, fa2, fa7          // uy
    beqz    t0, .Lfail
    fmul.s  fa1, fa0, fa1
    fmul.s  fa4, fa0, fa4
    fmul.s  fa6, fa0, fa6
    li      a0, 1
    fsw     fa4, 0(a1)
    fsw     fa6, 4(a1)
    fsw     fa1, 8(a1)
    j       .Lret
.Lfail:
    li      a0, 0
.Lret:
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
    ret
    .size   astro_propagate_f, .-astro_propagate_f

// ---------------------------------------------------------------------------------------------
// float astro_elevation_f(const FastSkyConsts* k, const float r[3], float seconds, float* range)
//
// FastSky::elevation(r, seconds, range): degrees; *range (km) if range isn't null.
// a0 = k, a1 = r, fa0 = seconds, a2 = range. Only scratch registers.
    .align  2
    .globl  astro_elevation_f
    .type   astro_elevation_f, @function
astro_elevation_f:
    lla     a4, astro_kc
    lui     a3, 0x80000
    flw     fa1, FS_ROT(a0)
    flw     fa2, FS_GMST0(a0)
    flw     fa3, KC_INV2PI(a4)
    flw     fa4, KC_TWOPI(a4)
    flw     ft0, 0(a4)
    flw     ft1, 4(a4)
    fmadd.s fa1, fa1, fa0, fa2          // rot seconds + gmst0
    flw     ft2, 8(a4)
    flw     ft3, 12(a4)
    fmul.s  fa2, fa1, fa3
    flw     ft5, 20(a4)
    flw     ft6, 24(a4)
    flw     ft7, 28(a4)
    fcvt.w.s t0, fa2, rdn
    flw     ft8, 32(a4)
    flw     ft9, 36(a4)
    fcvt.s.w fa2, t0
    flw     ft10, 40(a4)
    flw     ft11, 44(a4)
    fnmsub.s fa1, fa2, fa4, fa1         // g, the Earth's angle, wrapped
    SINCOS  fa1, fa0, fa2, fa0, fa2, fa3, fa4, fa5, fa6, fa7, t0, t1, t2, t3, t4, t5
    // fa0 = sin g, fa2 = cos g. ECEF less the observer, then east, north, up.
    flw     ft0, 0(a1)
    flw     ft1, 4(a1)
    flw     ft2, 8(a1)
    flw     ft3, FS_NOBSX(a0)
    flw     ft4, FS_NOBSY(a0)
    flw     ft5, FS_NOBSZ(a0)
    flw     ft6, FS_E0(a0)
    flw     ft7, FS_N0(a0)
    fmadd.s ft3, fa0, ft1, ft3          // s ry + nObsX
    fnmsub.s ft4, fa0, ft0, ft4         // nObsY - s rx
    flw     ft8, FS_U0(a0)
    flw     ft9, FS_E1(a0)
    fadd.s  ft5, ft2, ft5               // z = rz + nObsZ
    flw     ft10, FS_N1(a0)
    flw     ft11, FS_U1(a0)
    fmadd.s ft3, fa2, ft0, ft3          // x = c rx + ...
    fmadd.s ft4, fa2, ft1, ft4          // y = c ry + ...
    flw     fa3, FS_N2(a0)
    flw     fa4, FS_U2(a0)
    fmul.s  fa5, ft6, ft3               // e0 x
    fmul.s  fa6, ft7, ft3               // n0 x
    fmul.s  fa7, ft8, ft3               // u0 x
    flw     ft0, 4(a4)                  // 0.5
    fmadd.s fa5, ft9, ft4, fa5          // east
    fmadd.s fa6, ft10, ft4, fa6
    fmadd.s fa7, ft11, ft4, fa7
    flw     ft1, KC_AS0(a4)
    flw     ft2, KC_AS1(a4)
    fmadd.s fa6, fa3, ft5, fa6          // north
    fmadd.s fa7, fa4, ft5, fa7          // up
    flw     ft3, KC_AS2(a4)
    flw     ft4, KC_AS3(a4)
    flw     ft5, KC_AS4(a4)
    fmul.s  fa0, fa7, fa7               // u^2
    flw     ft6, KC_PIO2(a4)
    flw     ft7, KC_TWO(a4)
    fmadd.s fa0, fa6, fa6, fa0          // + n^2
    flw     ft8, KC_RAD2DEG(a4)
    fmadd.s fa0, fa5, fa5, fa0          // + e^2
    fsqrt.s fa0, fa0                    // range
    beqz    a2, 1f
    fsw     fa0, 0(a2)
1:  fdiv.s  fa1, fa7, fa0               // sin el = up / range
    // fastAsin: above a half, pi/2 - 2 asin(sqrt((1 - a) / 2)).
    fabs.s  fa2, fa1                    // a
    flt.s   t0, ft0, fa2                // a > 0.5
    bnez    t0, 2f
    fmul.s  fa3, fa2, fa2               // z = a^2
    fmv.s   fa4, fa2                    // t = a
    j       3f
2:  fnmsub.s fa3, ft0, fa2, ft0         // z = 0.5 - 0.5 a
    fmv.w.x fa5, zero
    fmax.s  fa3, fa3, fa5
    fsqrt.s fa4, fa3                    // t = sqrt(z)
3:  fmadd.s fa5, ft1, fa3, ft2
    fmul.s  fa6, fa3, fa4               // z t
    fmadd.s fa5, fa5, fa3, ft3
    fmadd.s fa5, fa5, fa3, ft4
    fmadd.s fa5, fa5, fa3, ft5
    fmadd.s fa5, fa5, fa6, fa4          // y = t + p (z t)
    beqz    t0, 4f
    fnmsub.s fa5, ft7, fa5, ft6         // pi/2 - 2 y
4:  fsgnj.s fa5, fa5, fa1
    fmul.s  fa0, fa5, ft8               // degrees
    ret
    .size   astro_elevation_f, .-astro_elevation_f

// ---------------------------------------------------------------------------------------------
// int astro_seen_f(const FastSkyConsts* k, const FastPassConsts* v, const float r[3],
//                  float seconds, int level, float out[2])
//
// FastSky::seen(r, v, seconds, level, out) (fast_orbit.cpp: seenC, magnitudeFromCos, sunlitF,
// and fast_math.h's fastAsin, fastAcos, fastLn, fastExp), its operations in its order. The
// satellite's and the Sun's east, north and up are worked side by side from the one turn of
// the Earth (their chains of 3-4 cycle multiply-adds interleaved), then each elevation; the
// rest only as far as the C goes: below the minimum, the Sun too high or in shadow, 0; level
// 0, 1; then the magnitude; level 2 with the naked eye judged, the margin.
// a0 = k, a1 = v, a2 = r, fa0 = seconds, a3 = level, a4 = out. a5 = level (a3 is SINCOS's
// sign mask), a6 = astro_kc, a7 = astro_kv. Kept through: fs0/fs1 = sin/cos of the Earth's
// turn, ft11 = range, fs3 = sin el, fs4 = el, fs5 = the Sun's el, fs6 = magnitude, fs7 = the
// sky's limit.

// FastPassConsts (fast_orbit.h; fast_orbit.cpp static_asserts the offsets).
.equ FP_SUNX,    0
.equ FP_SUNY,    4
.equ FP_SUNZ,    8
.equ FP_SUNDX,   12
.equ FP_SUNDY,   16
.equ FP_SUNDZ,   20
.equ FP_MOONX,   24
.equ FP_MOONY,   28
.equ FP_MOONZ,   32
.equ FP_MINEL,   36
.equ FP_SUNMAX,  40
.equ FP_STDMAG,  44
.equ FP_DARK,    48
.equ FP_MOONK,   52
.equ FP_JUDGE,   56

.equ KC_HALF, 4
.equ KC_ONE,  44

.equ KV_1E9,     0
.equ KV_MAG,     4
.equ KV_1E6,     8
.equ KV_PI,      12
.equ KV_LN0,     16
.equ KV_LN2LO,   52
.equ KV_LN2HI,   56
.equ KV_LOG2E,   60
.equ KV_EXP0,    64
.equ KV_M16364,  88
.equ KV_6P08,    92
.equ KV_050572,  96
.equ KV_025,     100
.equ KV_M025,    104
.equ KV_SINHALF, 108
.equ KV_M18,     112
.equ KV_M12,     116
.equ KV_M6,      120
.equ KV_46,      124
.equ KV_266,     128
.equ KV_5,       132
.equ KV_M1,      136
.equ KV_RE2,     140
.equ KV_TWO,     144
.equ KV_M16,     148
.equ KV_MHALF,   152
.equ KV_P16,     156

// FastPathConsts (pointers 4 bytes on RV32).
.equ FH_T0,    0
.equ FH_H,     4
.equ FH_N,     8
.equ FH_READY, 12
.equ FH_R,     16

    .section .rodata.astro_kv, "a"
    .align  4
astro_kv:
    .word   0x3089705f      // 1e-9            the unlit side's limit
    .word   0xbf8af967      // -2.5 / ln 10    magnitudes from fastLn
    .word   0x49742400      // 1e6             (1000 km)^2
    .word   0x40490fdb      // pi              fastAcos
    .word   0x3d9021bb      // 7.0376836292e-2 fastLn's polynomial, highest first
    .word   0xbdebd1b8      // -1.1514610310e-1
    .word   0x3def251a      // 1.1676998740e-1
    .word   0xbdfe5d4f      // -1.2420140846e-1
    .word   0x3e11e9bf      // 1.4249322787e-1
    .word   0xbe2aae50      // -1.6668057665e-1
    .word   0x3e4cceac      // 2.0000714765e-1
    .word   0xbe7ffffc      // -2.4999993993e-1
    .word   0x3eaaaaaa      // 3.3333331174e-1
    .word   0xb95e8083      // -2.12194440e-4  ln 2, its small part
    .word   0x3f318000      // 0.693359375     and its large
    .word   0x3fb8aa3b      // log2 e          fastExp
    .word   0x39506967      // 1.9875691500e-4 fastExp's polynomial, highest first
    .word   0x3ab743ce      // 1.3981999507e-3
    .word   0x3c088908      // 8.3334519073e-3
    .word   0x3d2aa9c1      // 4.1665795894e-2
    .word   0x3e2aaaaa      // 1.6666665459e-1
    .word   0x3f000000      // 5.0000001201e-1
    .word   0xbfd1758e      // -1.6364         Kasten and Young's airmass
    .word   0x40c28ef3      // 6.07995
    .word   0x3f0176de      // 0.50572
    .word   0x3e800000      // 0.25            magnitudes an airmass
    .word   0xbe800000      // -0.25
    .word   0x3c0ef9be      // sin 0.5 deg     the extinction's floor
    .word   0xc1900000      // -18             twilight
    .word   0xc1400000      // -12
    .word   0xc0c00000      // -6
    .word   0x3f2aaaab      // 4 / 6
    .word   0x3edddddd      // 2.6 / 6
    .word   0x40a00000      // 5
    .word   0xbf800000      // -1              the phase's clamp
    .word   0x4c1b2f2e      // Re^2            (float) (kEarthRadiusKm^2), the shadow
    .word   0x40000000      // 2               pathAtC's weights
    .word   0xbe2aaaab      // -1 / 6
    .word   0xbf000000      // -0.5
    .word   0x3e2aaaab      // 1 / 6

    .text

// fastAsin(x) in degrees -> y: needs ft0 = 0.5, ft1-ft5 its polynomial (KC_AS0-4), ft6 =
// pi/2, ft7 = 2, ft8 = 180/pi (as astro_elevation_f). Scratch a z t p zt; flag (int).
.macro ASIN_DEG x, y, a, z, t, p, zt, flag
    fabs.s    \a, \x
    flt.s     \flag, ft0, \a            // a > 0.5
    bnez      \flag, 1f
    fmul.s    \z, \a, \a                // z = a^2, t = a
    fmv.s     \t, \a
    j         2f
1:  fnmsub.s  \z, ft0, \a, ft0          // z = 0.5 - 0.5 a, at least 0
    fmv.w.x   \t, zero
    fmax.s    \z, \z, \t
    fsqrt.s   \t, \z
2:  fmadd.s   \p, ft1, \z, ft2
    fmul.s    \zt, \z, \t
    fmadd.s   \p, \p, \z, ft3
    fmadd.s   \p, \p, \z, ft4
    fmadd.s   \p, \p, \z, ft5
    fmadd.s   \p, \p, \zt, \t           // y = t + p (z t)
    beqz      \flag, 3f
    fnmsub.s  \p, ft7, \p, ft6          // pi/2 - 2 y
3:  fsgnj.s   \p, \p, \x
    fmul.s    \y, \p, ft8
.endm

// fastLn(x) -> y, x positive and normal. FP scratch f z p fe c; integer t3-t6.
//   e = exponent, m = mantissa in [1, 2), halved (e + 1) above sqrt(2); f = m - 1;
//   y = (P(f) f) z - 2.12e-4 e - z / 2; ln = 0.693359375 e + (f + y).
.macro LN x, y, f, z, p, fe, c
    fmv.x.w   t3, \x
    srli      t4, t3, 23
    slli      t3, t3, 9
    addi      t4, t4, -127              // e
    srli      t3, t3, 9
    lui       t5, 0x3f800
    or        t3, t3, t5                // m
    li        t5, 0x3fb504f3
    sltu      t6, t5, t3                // m > sqrt(2)
    add       t4, t4, t6
    slli      t6, t6, 23
    sub       t3, t3, t6                // m / 2 there
    fmv.w.x   \f, t3
    flw       \c, KC_ONE(a6)
    fcvt.s.w  \fe, t4
    fsub.s    \f, \f, \c                // f = m - 1 (exact)
    flw       \p, KV_LN0(a7)
    flw       \c, KV_LN0+4(a7)
    fmul.s    \z, \f, \f
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+8(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+12(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+16(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+20(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+24(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+28(a7)
    fmadd.s   \p, \p, \f, \c
    flw       \c, KV_LN0+32(a7)
    fmadd.s   \p, \p, \f, \c
    fmul.s    \p, \p, \f                // p f
    flw       \c, KV_LN2LO(a7)
    fmul.s    \p, \p, \z                // y = (p f) z
    fmadd.s   \p, \fe, \c, \p           // + e (-2.12e-4)
    flw       \c, KC_HALF(a6)
    fnmsub.s  \p, \c, \z, \p            // - z / 2
    flw       \c, KV_LN2HI(a7)
    fadd.s    \f, \f, \p                // f + y
    fmadd.s   \y, \fe, \c, \f           // + e 0.693359375
.endm

// fastExp(x) -> y, x within [-87, 88]. FP scratch n r z p c; integer t3, t4.
//   n = floor(x log2 e + 1/2), r = x - n ln 2 (two parts), y = (P(r) r^2 + r) + 1,
//   then n added to y's exponent.
.macro EXP x, y, n, r, z, p, c
    flw       \c, KV_LOG2E(a7)
    flw       \p, KC_HALF(a6)
    fmadd.s   \n, \x, \c, \p
    flw       \c, KV_LN2HI(a7)
    fcvt.w.s  t3, \n, rdn               // floorF
    fcvt.s.w  \n, t3
    fnmsub.s  \r, \n, \c, \x            // x - n 0.693359375
    flw       \c, KV_LN2LO(a7)
    fnmsub.s  \r, \n, \c, \r            // - n (-2.12e-4)
    flw       \p, KV_EXP0(a7)
    flw       \c, KV_EXP0+4(a7)
    fmul.s    \z, \r, \r
    fmadd.s   \p, \p, \r, \c
    flw       \c, KV_EXP0+8(a7)
    fmadd.s   \p, \p, \r, \c
    flw       \c, KV_EXP0+12(a7)
    fmadd.s   \p, \p, \r, \c
    flw       \c, KV_EXP0+16(a7)
    fmadd.s   \p, \p, \r, \c
    flw       \c, KV_EXP0+20(a7)
    fmadd.s   \p, \p, \r, \c
    flw       \c, KC_ONE(a6)
    fmadd.s   \p, \p, \z, \r            // p r^2 + r
    slli      t3, t3, 23
    fadd.s    \p, \p, \c                // + 1
    fmv.x.w   t4, \p
    add       t4, t4, t3                // times 2^n
    fmv.w.x   \y, t4
.endm

    .align  2
    .globl  astro_seen_f
    .type   astro_seen_f, @function
astro_seen_f:
    addi    sp, sp, -32
    fsw     fs0, 0(sp)
    fsw     fs1, 4(sp)
    fsw     fs2, 8(sp)
    fsw     fs3, 12(sp)
    fsw     fs4, 16(sp)
    fsw     fs5, 20(sp)
    fsw     fs6, 24(sp)
    fsw     fs7, 28(sp)
    mv      a5, a3
    lla     a6, astro_kc
    lla     a7, astro_kv
    lui     a3, 0x80000

    // The Earth's turn (astro_elevation_f's): fs0 = sin, fs1 = cos.
    flw     fa1, FS_ROT(a0)
    flw     fa2, FS_GMST0(a0)
    flw     fa3, KC_INV2PI(a6)
    flw     fa4, KC_TWOPI(a6)
    flw     ft0, 0(a6)
    flw     ft1, 4(a6)
    fmadd.s fa1, fa1, fa0, fa2          // rot seconds + gmst0
    flw     ft2, 8(a6)
    flw     ft3, 12(a6)
    fmul.s  fa2, fa1, fa3
    flw     ft5, 20(a6)
    flw     ft6, 24(a6)
    flw     ft7, 28(a6)
    fcvt.w.s t0, fa2, rdn
    flw     ft8, 32(a6)
    flw     ft9, 36(a6)
    fcvt.s.w fa2, t0
    flw     ft10, 40(a6)
    flw     ft11, 44(a6)
    fnmsub.s fa1, fa2, fa4, fa1         // wrapped
    SINCOS  fa1, fs0, fs1, fa0, fa2, fa3, fa4, fa5, fa6, fa7, t0, t1, t2, t3, t4, t5

    // The satellite (fa1, fa3, fa4 = r) and the Sun (fa5-fa7) less the observer, in ECEF,
    // then east, north, up: the two side by side.
    flw     fa1, 0(a2)
    flw     fa3, 4(a2)
    flw     fa4, 8(a2)
    flw     fa5, FP_SUNX(a1)
    flw     fa6, FP_SUNY(a1)
    flw     fa7, FP_SUNZ(a1)
    flw     ft0, FS_NOBSX(a0)
    flw     ft1, FS_NOBSY(a0)
    flw     ft2, FS_NOBSZ(a0)
    flw     ft3, FS_E0(a0)
    flw     ft4, FS_E1(a0)
    fmadd.s ft11, fs0, fa3, ft0         // s ry + nObsX
    fmadd.s fs2, fs0, fa6, ft0          // (the Sun's)
    fnmsub.s fs3, fs0, fa1, ft1         // nObsY - s rx
    fnmsub.s fs4, fs0, fa5, ft1
    flw     ft5, FS_N0(a0)
    flw     ft6, FS_N1(a0)
    fadd.s  fs5, fa4, ft2               // z = rz + nObsZ
    fadd.s  fs6, fa7, ft2
    flw     ft7, FS_N2(a0)
    flw     ft8, FS_U0(a0)
    fmadd.s ft11, fs1, fa1, ft11        // x = c rx + ...
    fmadd.s fs2, fs1, fa5, fs2
    flw     ft9, FS_U1(a0)
    flw     ft10, FS_U2(a0)
    fmadd.s fs3, fs1, fa3, fs3          // y = c ry + ...
    fmadd.s fs4, fs1, fa6, fs4
    fmul.s  fa1, ft3, ft11              // e0 x
    fmul.s  fa5, ft3, fs2
    fmul.s  fa3, ft5, ft11              // n0 x
    fmul.s  fa6, ft5, fs2
    fmul.s  fa4, ft8, ft11              // u0 x
    fmul.s  fa7, ft8, fs2
    fmadd.s fa1, ft4, fs3, fa1          // east = e1 y + e0 x
    fmadd.s fa5, ft4, fs4, fa5
    fmadd.s fa3, ft6, fs3, fa3          // n1 y + n0 x
    fmadd.s fa6, ft6, fs4, fa6
    fmadd.s fa4, ft9, fs3, fa4          // u1 y + u0 x
    fmadd.s fa7, ft9, fs4, fa7
    fmadd.s fa3, ft7, fs5, fa3          // north = n2 z + ...
    fmadd.s fa6, ft7, fs6, fa6
    fmadd.s fa4, ft10, fs5, fa4         // up = u2 z + ...
    fmadd.s fa7, ft10, fs6, fa7
    flw     ft0, KC_HALF(a6)            // fastAsin's constants, as astro_elevation_f
    flw     ft1, KC_AS0(a6)
    fmul.s  ft11, fa4, fa4              // u^2
    fmul.s  fs2, fa7, fa7
    flw     ft2, KC_AS1(a6)
    flw     ft3, KC_AS2(a6)
    fmadd.s ft11, fa3, fa3, ft11        // + n^2
    fmadd.s fs2, fa6, fa6, fs2
    flw     ft4, KC_AS3(a6)
    flw     ft5, KC_AS4(a6)
    fmadd.s ft11, fa1, fa1, ft11        // + e^2
    fmadd.s fs2, fa5, fa5, fs2
    flw     ft6, KC_PIO2(a6)
    flw     ft7, KC_TWO(a6)
    fsqrt.s ft11, ft11                  // range
    fsqrt.s fs2, fs2                    // the Sun's
    flw     ft8, KC_RAD2DEG(a6)
    fdiv.s  fs3, fa4, ft11              // sin el = up / range
    fdiv.s  fa7, fa7, fs2               // the Sun's

    // Seen: at or above the minimum, the Sun at or below its highest, in sunlight.
    ASIN_DEG fs3, fs4, fa0, fa1, fa2, fa3, fa4, t0
    flw     fa5, FP_MINEL(a1)
    flt.s   t0, fs4, fa5                // el < minEl
    bnez    t0, .Lseen0
    ASIN_DEG fa7, fs5, fa0, fa1, fa2, fa3, fa4, t0
    flw     fa5, FP_SUNMAX(a1)
    flt.s   t0, fa5, fs5                // sunEl > sunMax
    bnez    t0, .Lseen0
    // sunlitF: fa1, fa3, fa4 = r, fa5-fa7 = the Sun's direction (kept for the phase).
    flw     fa1, 0(a2)
    flw     fa3, 4(a2)
    flw     fa4, 8(a2)
    flw     fa5, FP_SUNDX(a1)
    flw     fa6, FP_SUNDY(a1)
    flw     fa7, FP_SUNDZ(a1)
    fmul.s  fa0, fa4, fa7               // rz sz
    fmadd.s fa0, fa3, fa6, fa0          // + ry sy
    fmadd.s fa0, fa1, fa5, fa0          // along = + rx sx
    fmv.w.x ft9, zero
    flt.s   t0, ft9, fa0                // along > 0: the Sun's side
    bnez    t0, 1f
    fnmsub.s ft9, fa5, fa0, fa1         // r - s along
    fnmsub.s ft10, fa6, fa0, fa3
    fnmsub.s fs2, fa7, fa0, fa4
    flw     fs7, KV_RE2(a7)
    fmul.s  fs6, fs2, fs2
    fmadd.s fs6, ft10, ft10, fs6
    fmadd.s fs6, ft9, ft9, fs6
    flt.s   t0, fs7, fs6                // outside the shadow's cylinder
    beqz    t0, .Lseen0
1:  blez    a5, .Lseen1                 // level 0: seen, nothing more

    // The phase angle's cosine: the observer's TEME position less r, on the Sun's direction.
    flw     ft9, FS_NOBSX(a0)
    flw     ft10, FS_NOBSY(a0)
    flw     fs2, FS_NOBSZ(a0)
    fmul.s  fa0, fs0, ft10              // s nObsY
    fmul.s  fa2, fs1, ft10              // c nObsY
    fneg.s  fs6, fs2                    // -nObsZ
    fnmsub.s fa0, fs1, ft9, fa0         // -c nObsX + s nObsY
    fnmadd.s fa2, fs0, ft9, fa2         // -s nObsX - c nObsY
    fsub.s  fs6, fs6, fa4               // tz
    fsub.s  fa0, fa0, fa1               // tx
    fsub.s  fa2, fa2, fa3               // ty
    fmul.s  fs7, fs6, fa7               // tz sz
    fmadd.s fs7, fa2, fa6, fs7          // + ty sy
    flw     fs6, FP_STDMAG(a1)
    fmadd.s fs7, fa0, fa5, fs7          // + tx sx
    feq.s   t0, fs6, fs6
    fdiv.s  fs7, fs7, ft11              // cos phase = ... / range
    beqz    t0, .Lmagnan                // no standard magnitude: NAN

    // magnitudeFromCos: c clamped to [-1, 1]; F = acos(-c) c + sqrt(1 - c^2).
    flw     fa0, KV_M1(a7)
    flw     fa1, KC_ONE(a6)
    fmax.s  fs7, fs7, fa0
    fmin.s  fs7, fs7, fa1               // c
    fneg.s  fa2, fs7                    // x = -c
    fabs.s  fa3, fs7                    // |x|
    fnmsub.s fs2, fs7, fs7, fa1         // 1 - c^2
    flt.s   t1, ft0, fa3                // |x| > 0.5
    fsqrt.s fs2, fs2                    // sqrt(1 - c^2) (the acos in its shadow)
    bnez    t1, 1f
    fmul.s  fa4, fa2, fa2               // z = x^2, t = x
    fmv.s   fa5, fa2
    j       2f
1:  fnmsub.s fa4, ft0, fa3, ft0         // z = 0.5 - 0.5 |x|, at least 0
    fmv.w.x fa5, zero
    fmax.s  fa4, fa4, fa5
    fsqrt.s fa5, fa4                    // t = sqrt(z)
2:  fmadd.s fa6, ft1, fa4, ft2
    fmul.s  fa7, fa4, fa5               // z t
    fmadd.s fa6, fa6, fa4, ft3
    fmadd.s fa6, fa6, fa4, ft4
    fmadd.s fa6, fa6, fa4, ft5
    fmadd.s fa6, fa6, fa7, fa5          // y = t + p (z t)
    bnez    t1, 3f
    fsub.s  fa6, ft6, fa6               // acos = pi/2 - y
    j       4f
3:  fmv.w.x fa3, zero
    flt.s   t2, fa3, fa2                // x > 0
    beqz    t2, 5f
    fadd.s  fa6, fa6, fa6               // acos = 2 y
    j       4f
5:  flw     fa3, KV_PI(a7)
    fnmsub.s fa6, ft7, fa6, fa3         // acos = pi - 2 y
4:  flw     fa1, KV_1E9(a7)
    fmadd.s fa6, fa6, fs7, fs2          // F = acos(-c) c + sqrt(1 - c^2)
    flw     fa2, KV_1E6(a7)
    fmul.s  fa3, ft11, ft11             // range^2
    flt.s   t0, fa1, fa6                // F > 1e-9
    beqz    t0, .Lmagnan                // the unlit side: NAN
    fmul.s  fa1, fa6, fa2               // F 1e6
    fdiv.s  fa1, fa1, fa3               // / range^2
    LN      fa1, fa0, fa2, fa3, fa4, fa5, fa6
    flw     fa1, KV_MAG(a7)
    fmadd.s fs6, fa1, fa0, fs6          // mag = stdMag - 2.5 log10(..)
    fsw     fs6, 0(a4)
    li      t0, 2
    blt     a5, t0, .Lseen1             // level 1: the magnitude only
    lw      t0, FP_JUDGE(a1)
    feq.s   t1, fs6, fs6
    beqz    t0, .Lseen1
    beqz    t1, .Lseen1                 // (a NAN magnitude: no margin)

    // The sky's limit: the class's, twilight's if brighter, less the Moon's share.
    flw     fs7, FP_DARK(a1)
    flw     fa0, KV_M18(a7)
    flt.s   t0, fa0, fs5                // sunEl > -18
    beqz    t0, .Ltwilit
    flw     fa1, KV_M6(a7)
    flw     fa2, KC_ONE(a6)             // twilight 1 from -6 up
    fle.s   t1, fa1, fs5
    bnez    t1, 2f
    flw     fa3, KV_M12(a7)
    fle.s   t1, fa3, fs5                // sunEl >= -12
    beqz    t1, 1f
    fsub.s  fa4, fa1, fs5               // -6 - sunEl
    flw     fa5, KV_46(a7)
    fmadd.s fa2, fa4, fa5, fa2          // 1 + (..) 4/6
    j       2f
1:  fsub.s  fa4, fa3, fs5               // -12 - sunEl
    flw     fa5, KV_266(a7)
    flw     fa6, KV_5(a7)
    fmadd.s fa2, fa4, fa5, fa6          // 5 + (..) 2.6/6
2:  fmin.s  fs7, fs7, fa2
.Ltwilit:
    flw     fa0, FP_MOONK(a1)
    fmv.w.x fa1, zero
    flt.s   t0, fa1, fa0                // moonK > 0
    beqz    t0, .Lmoonless
    // The Moon's east, north, up (fa2, fa3, fa4 = its position).
    flw     fa2, FP_MOONX(a1)
    flw     fa3, FP_MOONY(a1)
    flw     fa4, FP_MOONZ(a1)
    flw     ft0, FS_NOBSX(a0)
    flw     ft1, FS_NOBSY(a0)
    flw     ft2, FS_NOBSZ(a0)
    flw     ft6, FS_E0(a0)
    flw     ft7, FS_N0(a0)
    fmadd.s ft3, fs0, fa3, ft0          // s my + nObsX
    fnmsub.s ft4, fs0, fa2, ft1         // nObsY - s mx
    flw     ft8, FS_U0(a0)
    flw     ft9, FS_E1(a0)
    fadd.s  ft5, fa4, ft2               // z
    flw     ft10, FS_N1(a0)
    fmadd.s ft3, fs1, fa2, ft3          // x
    fmadd.s ft4, fs1, fa3, ft4          // y
    flw     fa5, FS_U1(a0)
    flw     fa6, FS_N2(a0)
    flw     fa7, FS_U2(a0)
    fmul.s  fa2, ft6, ft3               // e0 x
    fmul.s  fa3, ft7, ft3               // n0 x
    fmul.s  fa4, ft8, ft3               // u0 x
    fmadd.s fa2, ft9, ft4, fa2          // east
    fmadd.s fa3, ft10, ft4, fa3
    fmadd.s fa4, fa5, ft4, fa4
    fmadd.s fa3, fa6, ft5, fa3          // north
    fmadd.s fa4, fa7, ft5, fa4          // up
    flt.s   t0, fa1, fa4                // up > 0: above the horizon
    beqz    t0, .Lmoonless
    fmul.s  fa5, fa4, fa4
    fmadd.s fa5, fa3, fa3, fa5
    fmadd.s fa5, fa2, fa2, fa5
    fsqrt.s fa5, fa5                    // its range
    fdiv.s  fa5, fa4, fa5               // sin of its elevation
    fnmsub.s fs7, fa0, fa5, fs7         // limit - moonK sin
.Lmoonless:
    // Extinction: 0.25 (airmass - 1), airmass = 1 / (sin el + 0.50572 exp(-1.6364 ln(el + 6.07995))),
    // el at least 0.5 degrees.
    flw     fa0, KC_HALF(a6)
    fmv.s   fa1, fs4                    // el
    fmv.s   fa2, fs3                    // sin el
    flt.s   t0, fs4, fa0                // el < 0.5
    beqz    t0, 1f
    fmv.s   fa1, fa0
    flw     fa2, KV_SINHALF(a7)
1:  flw     fa3, KV_6P08(a7)
    fadd.s  fa1, fa1, fa3
    LN      fa1, fa4, fa3, fa5, fa6, fa7, ft0
    flw     fa3, KV_M16364(a7)
    fmul.s  fa4, fa3, fa4               // -1.6364 ln(..)
    EXP     fa4, fa5, fa3, fa6, fa7, ft0, ft1
    flw     fa3, KV_050572(a7)
    flw     fa4, KC_ONE(a6)
    fmadd.s fa5, fa3, fa5, fa2          // sin el + 0.50572 (..)
    flw     fa3, KV_025(a7)
    flw     fa6, KV_M025(a7)
    fdiv.s  fa5, fa4, fa5               // airmass
    fmadd.s fa5, fa3, fa5, fa6          // 0.25 airmass - 0.25
    fadd.s  fa5, fs6, fa5               // mag + extinction
    fsub.s  fa5, fs7, fa5               // margin
    fsw     fa5, 4(a4)
    j       .Lseen1

.Lmagnan:
    lui     t0, 0x7fc00                 // NAN
    sw      t0, 0(a4)
.Lseen1:
    li      a0, 1
    j       .Lseenret
.Lseen0:
    li      a0, 0
.Lseenret:
    flw     fs0, 0(sp)
    flw     fs1, 4(sp)
    flw     fs2, 8(sp)
    flw     fs3, 12(sp)
    flw     fs4, 16(sp)
    flw     fs5, 20(sp)
    flw     fs6, 24(sp)
    flw     fs7, 28(sp)
    addi    sp, sp, 32
    ret
    .size   astro_seen_f, .-astro_seen_f

// ---------------------------------------------------------------------------------------------
// int astro_path_f(const FastPathConsts* p, float x, float out[3])
//
// pathAtC(p, x, out): 1 with out the position at x, cubic through the four knots around it;
// 0 (out untouched) if they aren't ready. a0 = p, fa0 = x, a1 = out. Only scratch registers.
// floorF is fcvt.w.s round-down, as in astro_propagate_f; the clamp of the knot's index is
// two branches.
    .align  2
    .globl  astro_path_f
    .type   astro_path_f, @function
astro_path_f:
    flw     fa1, FH_T0(a0)
    flw     fa2, FH_H(a0)
    lw      t1, FH_N(a0)
    lw      t2, FH_READY(a0)
    fsub.s  fa1, fa0, fa1               // x - t0
    lw      t3, FH_R(a0)
    lla     t4, astro_kv
    lla     t5, astro_kc
    fdiv.s  fa1, fa1, fa2               // u = (x - t0) / h
    addi    t1, t1, -3                  // n - 3
    flw     ft8, KC_ONE(t5)
    flw     ft9, KV_TWO(t4)
    flw     ft10, KV_M16(t4)
    flw     ft11, KC_HALF(t5)
    fcvt.w.s t0, fa1, rdn               // floor(u)
    addi    t0, t0, -1                  // i, at least 0, at most n - 3
    bgez    t0, 1f
    li      t0, 0
1:  ble     t0, t1, 2f
    mv      t0, t1
2:  add     t6, t2, t0
    lbu     t6, 0(t6)
    beqz    t6, 3f                      // knots i..i+3 not ready
    slli    t6, t0, 1
    add     t6, t6, t0
    slli    t6, t6, 2
    add     t3, t3, t6                  // the knots i.. (12 bytes each)
    addi    t0, t0, 1
    fcvt.s.w fa2, t0                    // i + 1
    flw     fa0, KV_MHALF(t4)
    flw     ft7, KV_P16(t4)
    fsub.s  fa1, fa1, fa2               // s = u - (i + 1)
    flw     ft0, 0(t3)                  // knot i
    flw     ft1, 4(t3)
    fadd.s  fa3, fa1, ft8               // a = s + 1
    fsub.s  fa4, fa1, ft8               // c = s - 1
    fsub.s  fa5, fa1, ft9               // d = s - 2
    flw     ft2, 8(t3)
    flw     ft3, 12(t3)                 // knot i + 1
    fmul.s  fa6, fa1, fa4               // sc = s c
    fmul.s  fa7, fa3, fa5               // ad = a d
    flw     ft4, 16(t3)
    flw     ft5, 20(t3)
    flw     ft6, 24(t3)                 // knot i + 2 (x)
    fmul.s  fa2, fa6, fa5               // sc d
    fmul.s  fa5, fa7, fa4               // ad c
    fmul.s  fa4, fa7, fa1               // ad s
    fmul.s  fa3, fa6, fa3               // sc a
    flw     fa6, 28(t3)
    flw     fa7, 32(t3)
    fmul.s  fa2, fa2, ft10              // w0 = sc d (-1/6)
    fmul.s  fa5, fa5, ft11              // w1 = ad c 0.5
    fmul.s  fa4, fa4, fa0               // w2 = ad s (-0.5)
    fmul.s  fa3, fa3, ft7               // w3 = sc a (1/6)
    fmul.s  ft0, fa2, ft0               // w0 p0
    fmul.s  ft1, fa2, ft1
    fmul.s  ft2, fa2, ft2
    flw     ft8, 36(t3)                 // knot i + 3
    flw     ft9, 40(t3)
    flw     ft10, 44(t3)
    fmadd.s ft0, fa5, ft3, ft0          // + w1 p1
    fmadd.s ft1, fa5, ft4, ft1
    fmadd.s ft2, fa5, ft5, ft2
    fmadd.s ft0, fa4, ft6, ft0          // + w2 p2
    fmadd.s ft1, fa4, fa6, ft1
    fmadd.s ft2, fa4, fa7, ft2
    fmadd.s ft0, fa3, ft8, ft0          // + w3 p3
    fmadd.s ft1, fa3, ft9, ft1
    fmadd.s ft2, fa3, ft10, ft2
    li      a0, 1
    fsw     ft0, 0(a1)
    fsw     ft1, 4(a1)
    fsw     ft2, 8(a1)
    ret
3:  li      a0, 0
    ret
    .size   astro_path_f, .-astro_path_f

#endif
