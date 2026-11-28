// The globe's pixel loops (globe_kernels.cpp) with the ESP32-P4's PIE vector instructions:
// 128-bit registers q0-q7, four 32-bit or eight 16-bit lanes. Built for the P4 only, with
// -DGLOBE_PIE; globe_kernels.cpp calls these through expandRow565(), lerpColumns() and
// fill565(), which keep their C twins (expandRow565C, lerpColumnsC, fill565C) as the
// reference. tools/globe_pie_check runs both under qemu with the P4's PIE and compares them bit
// for bit.
//
// The sums are the C's exactly: 32-bit lanes for the blends (values have 14 bits of fraction
// and 5-6 above, too many for 16-bit lanes), arithmetic shifts, masks, and no lane that ever
// overflows where the C's int sums don't. So nothing here leans on the PIE manual's open
// questions (saturating or wrapping adds, logical or arithmetic vsr.u32, vsl past the lane).
//
// A PIE load or store takes its address only from x8-x15 or x24-x31 (s0, s1, a0-a5, s8-s11,
// t3-t6), as does esp.movx.w.sar its value. No hardware loops (esp.lp.*): plain addi/bnez.
// q0-q7, SAR and SAR_BYTE are scratch: nothing in the ABI keeps them, and FreeRTOS saves a
// task's PIE state when another task takes the unit.

#if defined(__riscv) && defined(GLOBE_PIE)

// q4 = the four columns at pa (any 4-byte alignment), q5 = the four after them (at pc =
// pa + 4); both pointers on by 16. Each unaligned load is two aligned ones and a byte shift
// by SAR_BYTE, which esp.ld.128.usar sets from the address. Reads up to 16 bytes past pc + 15.
.macro COLUMNS pa, pc
    esp.ld.128.usar.ip  q4, \pa, 16
    esp.vld.128.ip      q5, \pa, 0
    esp.src.q           q4, q4, q5          // c[j], j = the four blocks
    esp.ld.128.usar.ip  q5, \pc, 16
    esp.vld.128.ip      q6, \pc, 0
    esp.src.q           q5, q5, q6          // c[j + 1]
.endm

// ---------------------------------------------------------------------------------------------
// void globe_expand4_pie(const int32_t* r, const int32_t* g, const int32_t* b, int quads,
//                        const int32_t* tab, uint16_t* out, int swap);
//
// expandRow565 with S = 4 for 4 * quads whole blocks: r, g and b point at the first block's
// column (any 4-byte alignment), out at its first pixel (16-byte aligned). tab (16-byte
// aligned) is seven vectors: the dither t[k] = th[k] in all four lanes for k = 0..3, then
// 0xF800, 0x07E0 and 0x00030003 in every lane.
//
// Four blocks a turn, one to a lane: per channel, d = c[j+1] - c[j], step = d >> 2, the first
// pixel's centre V0 = c[j] + (d >> 3) (= c[j] + (step >> 1)), and pixel k of each block is
// V0 + k step, plus t[k] (x & 3 = k in a block of four), shifted and masked into place in P_k
// (q0-q3, lane j = block j's pixel k). Then the four P's are transposed into pixel order by
// zips, which take the low 16 bits of each lane as the C's (uint16_t) does.
//
// Byte-swapped frames: the C's (v >> 8) | (v << 8) also brings v's bits 16-23 into the high
// byte, and blue's (uint32_t)(b + t) >> 14 has bits 16 and 17 (b + t's top two bits; nought
// unless b + t is negative or past 2^30). They come from the zips' high halves (q1, q3),
// masked by 3 and or-ed in before the swap, so the swapped pixels are the C's for any input.
// Blue's shift is arithmetic here and logical in the C: the same bits 0-17.
// ---------------------------------------------------------------------------------------------

// t[k] in q5, V_k + t[k], V on by step (unless last), shifted by SAR.
.macro TERM4 next, last
    esp.vld.128.ip      q5, a4, \next       // t[k]
    esp.vadd.s32        q5, q5, q4          // V_k + t[k]
  .if \last == 0
    esp.vadd.s32        q4, q4, q6          // V_k+1
  .endif
    esp.vsr.s32         q5, q5
.endm

// d, step (q6) and V0 (q4) from the columns.
.macro BLEND4
    esp.vsub.s32        q5, q5, q4          // d
    esp.movx.w.sar      a3                  // 2
    esp.vsr.s32         q6, q5              // step = d >> 2
    esp.movx.w.sar      t6                  // 3
    esp.vsr.s32         q5, q5              // d >> 3 = step >> 1
    esp.vadd.s32        q4, q4, q5          // V0
.endm

// tab walk (a4): MR at 64 on entry; red's mask, t0-t3, green's mask, t0-t3, t0-t3 for blue,
// then (swapped) the mask of 3; back at 64 at the end of each turn.
.macro QUAD4 swap
    // Red: ((V + t) >> 3) & 0xF800 into P_k.
    COLUMNS a0, t3
    BLEND4                                  // SAR is 3, red's shift
    esp.vld.128.ip      q7, a4, -64         // 0xF800; a4 at t0
    TERM4 16, 0
    esp.andq            q0, q5, q7
    TERM4 16, 0
    esp.andq            q1, q5, q7
    TERM4 16, 0
    esp.andq            q2, q5, q7
    TERM4 32, 1                             // a4 at green's mask
    esp.andq            q3, q5, q7
    // Green: ((V + t) >> 9) & 0x07E0.
    COLUMNS a1, t4
    BLEND4
    esp.vld.128.ip      q7, a4, -80         // 0x07E0; a4 at t0
    esp.movx.w.sar      s0                  // 9
    TERM4 16, 0
    esp.andq            q5, q5, q7
    esp.orq             q0, q0, q5
    TERM4 16, 0
    esp.andq            q5, q5, q7
    esp.orq             q1, q1, q5
    TERM4 16, 0
    esp.andq            q5, q5, q7
    esp.orq             q2, q2, q5
    TERM4 -48, 1                            // a4 at t0
    esp.andq            q5, q5, q7
    esp.orq             q3, q3, q5
    // Blue: (V + t) >> 14, all of it.
    COLUMNS a2, t5
    BLEND4
    esp.movx.w.sar      s1                  // 14
    TERM4 16, 0
    esp.orq             q0, q0, q5
    TERM4 16, 0
    esp.orq             q1, q1, q5
    TERM4 16, 0
    esp.orq             q2, q2, q5
  .if \swap
    TERM4 48, 1                             // a4 at the mask of 3
  .else
    TERM4 16, 1                             // a4 at red's mask
  .endif
    esp.orq             q3, q3, q5
    // Pixel order: q0 = (P0, P1) of blocks 0-3 as 16-bit pairs, q1 their high halves;
    // q2 = (P2, P3), q3 likewise; then q0 = blocks 0 and 1, q2 = blocks 2 and 3.
    esp.vzip.16         q0, q1
    esp.vunzip.32       q0, q1
    esp.vzip.16         q2, q3
    esp.vunzip.32       q2, q3
  .if \swap
    esp.vld.128.ip      q7, a4, -32         // 0x00030003; a4 at red's mask
    esp.andq            q1, q1, q7          // blue's bits 16 and 17...
    esp.orq             q0, q0, q1          // ...under the low byte, as the C's swap has them
    esp.andq            q3, q3, q7
    esp.orq             q2, q2, q3
    esp.vzip.32         q0, q2
    esp.vunzip.8        q0, q2              // a byte swap of both: q2 = q0's, q0 = q2's
    esp.vzip.8          q2, q0
    esp.vst.128.ip      q2, a5, 16
    esp.vst.128.ip      q0, a5, 16
  .else
    esp.vzip.32         q0, q2
    esp.vst.128.ip      q0, a5, 16
    esp.vst.128.ip      q2, a5, 16
  .endif
.endm

    .text
    .align  2
    .global globe_expand4_pie
    .type   globe_expand4_pie, @function
globe_expand4_pie:
    blez    a3, 9f
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sw      s1, 8(sp)
    addi    t3, a0, 4               // each channel's next columns
    addi    t4, a1, 4
    addi    t5, a2, 4
    mv      a7, a3                  // turns
    li      a3, 2                   // the shifts, for esp.movx.w.sar
    li      t6, 3
    li      s0, 9
    li      s1, 14
    addi    a4, a4, 64              // at red's mask
    beqz    a6, 2f
1:
    QUAD4   1
    addi    a7, a7, -1
    bnez    a7, 1b
    j       3f
2:
    QUAD4   0
    addi    a7, a7, -1
    bnez    a7, 2b
3:
    lw      s0, 12(sp)
    lw      s1, 8(sp)
    addi    sp, sp, 16
9:
    ret
    .size   globe_expand4_pie, .-globe_expand4_pie

// ---------------------------------------------------------------------------------------------
// void globe_rows4_pie(const GlobeRows4K* k);
//
// blockRow4 (globe_kernels.cpp): a block row of the grid with S = 4, its pixel rows' columns and
// then their blocks. First the columns, eight at a time for each channel, all four rows at once:
// lerpColumns' (top << 8) + (bot - top) fy with fy = 32 + 64 r is c0 = 256 top + E for row 0,
// E = 32 bot - 32 top, and each next row's is the last plus 2E - the same whole numbers, made
// with 16 x 16 -> 32-bit multiplies (SAR 0: unshifted) and adds that never come near 2^31 (|c| <
// 2^24 for any int16 input), stored at work + (4c + r) kWorkCols4. Then each row's four whole
// blocks a turn as globe_expand4_pie, from those columns, with row r's dither from tab + 28 r.
// Reads up to 16 bytes past top's and bot's last column of each channel (8 octs on), and the
// work up to 16 bytes past the last block's column.
// ---------------------------------------------------------------------------------------------
.equ R4_top, 0
.equ R4_bot, 4
.equ R4_chan, 8
.equ R4_work, 12
.equ R4_octs, 16
.equ R4_out, 20
.equ R4_stride, 24
.equ R4_rows, 28
.equ R4_quads, 32
.equ R4_q0, 36
.equ R4_swap, 40
.equ R4_COLS, 192 * 4                 // a row of one channel in work (kWorkCols4 int32), bytes
.equ R4_CHAN, 4 * R4_COLS             // a channel's four rows

    .align  2
    .global globe_rows4_pie
    .type   globe_rows4_pie, @function
globe_rows4_pie:
    addi    sp, sp, -64
    sw      s0, 60(sp)
    sw      s1, 56(sp)
    sw      s2, 52(sp)
    sw      s3, 48(sp)
    sw      s4, 44(sp)
    sw      s5, 40(sp)
    sw      s6, 36(sp)
    sw      s7, 32(sp)
    sw      s8, 28(sp)
    sw      s9, 24(sp)
    sw      s10, 20(sp)
    mv      s2, a0
    li      t0, 32
    sh      t0, 0(sp)
    li      t0, 256
    sh      t0, 2(sp)
    mv      t3, sp
    esp.vldbc.16.ip     q6, t3, 2       // 32 in every lane
    esp.vldbc.16.ip     q7, t3, 0       // 256
    li      a2, 0
    esp.movx.w.sar      a2              // the products unshifted
    lw      a0, R4_top(s2)
    lw      a1, R4_bot(s2)
    lw      s5, R4_chan(s2)
    lw      s3, R4_work(s2)
    lw      s4, R4_octs(s2)
    li      s6, 3                       // channels
    li      s7, R4_COLS
.Lr4chan:
    mv      a2, s3                      // row 0 of this channel's columns
    add     a3, a2, s7
    add     a4, a3, s7
    add     a5, a4, s7
    mv      t4, a0
    mv      t5, a1
    mv      t0, s4
.Lr4oct:
    esp.ld.128.usar.ip  q0, t4, 16
    esp.vld.128.ip      q2, t4, 0
    esp.src.q           q0, q0, q2      // top, 8 columns
    esp.ld.128.usar.ip  q1, t5, 16
    esp.vld.128.ip      q3, t5, 0
    esp.src.q           q1, q1, q3      // bot
    esp.vmul.s32.s16xs16 q2, q3, q1, q6 // 32 bot: q2 columns 0-3, q3 4-7
    esp.vmul.s32.s16xs16 q4, q5, q0, q6 // 32 top
    esp.vsub.s32        q2, q2, q4
    esp.vsub.s32        q3, q3, q5      // E
    esp.vmul.s32.s16xs16 q4, q5, q0, q7 // 256 top
    esp.vadd.s32        q4, q4, q2
    esp.vadd.s32        q5, q5, q3      // row 0 (fy 32)
    esp.vst.128.ip      q4, a2, 16
    esp.vst.128.ip      q5, a2, 16
    esp.vadd.s32        q2, q2, q2
    esp.vadd.s32        q3, q3, q3      // 2E
    esp.vadd.s32        q4, q4, q2
    esp.vadd.s32        q5, q5, q3      // row 1 (fy 96)
    esp.vst.128.ip      q4, a3, 16
    esp.vst.128.ip      q5, a3, 16
    esp.vadd.s32        q4, q4, q2
    esp.vadd.s32        q5, q5, q3      // row 2 (fy 160)
    esp.vst.128.ip      q4, a4, 16
    esp.vst.128.ip      q5, a4, 16
    esp.vadd.s32        q4, q4, q2
    esp.vadd.s32        q5, q5, q3      // row 3 (fy 224)
    esp.vst.128.ip      q4, a5, 16
    esp.vst.128.ip      q5, a5, 16
    addi    t0, t0, -1
    bnez    t0, .Lr4oct
    add     a0, a0, s5                  // the next channel
    add     a1, a1, s5
    li      t1, R4_CHAN
    add     s3, s3, t1
    addi    s6, s6, -1
    bnez    s6, .Lr4chan

    // The blocks, row by row.
    lw      s3, R4_work(s2)
    lw      t1, R4_q0(s2)
    add     s3, s3, t1                  // row 0's r column of block b0
    lw      s4, R4_quads(s2)
    lw      s6, R4_rows(s2)
    lw      s7, R4_out(s2)
    lw      s8, R4_stride(s2)
    lw      s10, R4_swap(s2)
    lw      s9, R4_work(s2)
    li      t1, 3 * R4_CHAN
    add     s9, s9, t1                  // row 0's tab
    li      a3, 2                       // the shifts, for esp.movx.w.sar
    li      t6, 3
    li      s0, 9
    li      s1, 14
.Lr4row:
    mv      a0, s3
    li      t1, R4_CHAN
    add     a1, a0, t1
    add     a2, a1, t1
    addi    t3, a0, 4
    addi    t4, a1, 4
    addi    t5, a2, 4
    addi    a4, s9, 64                  // at red's mask
    mv      a5, s7
    mv      a7, s4
    beqz    s10, 2f
1:
    QUAD4   1
    addi    a7, a7, -1
    bnez    a7, 1b
    j       3f
2:
    QUAD4   0
    addi    a7, a7, -1
    bnez    a7, 2b
3:
    addi    s3, s3, R4_COLS
    addi    s9, s9, 112
    add     s7, s7, s8
    addi    s6, s6, -1
    bnez    s6, .Lr4row

    lw      s0, 60(sp)
    lw      s1, 56(sp)
    lw      s2, 52(sp)
    lw      s3, 48(sp)
    lw      s4, 44(sp)
    lw      s5, 40(sp)
    lw      s6, 36(sp)
    lw      s7, 32(sp)
    lw      s8, 28(sp)
    lw      s9, 24(sp)
    lw      s10, 20(sp)
    addi    sp, sp, 64
    ret
    .size   globe_rows4_pie, .-globe_rows4_pie

// ---------------------------------------------------------------------------------------------
// void globe_expand2_pie(const int32_t* r, const int32_t* g, const int32_t* b, int quads,
//                        const int32_t* tab, uint16_t* out, int swap);
//
// The same with S = 2: four blocks of two pixels a turn, step = d >> 1, V0 = c[j] + (step >> 1).
// tab (16-byte aligned): the dither for pixel 0 and pixel 1 of each lane's block (th[x & 3],
// which alternates from block to block), then the three masks as for S = 4. With only P0 and
// P1 the masks stay in registers: q7 red's, q3 green's, q2 the swap's.
// ---------------------------------------------------------------------------------------------

.macro BLEND2
    esp.vsub.s32        q5, q5, q4          // d
    esp.movx.w.sar      a3                  // 1
    esp.vsr.s32         q6, q5              // step = d >> 1
    esp.vsr.s32         q5, q6              // step >> 1
    esp.vadd.s32        q4, q4, q5          // V0
.endm

.macro QUAD2 swap
    // Red
    COLUMNS a0, t3
    BLEND2
    esp.movx.w.sar      t6                  // 3
    TERM4 16, 0
    esp.andq            q0, q5, q7
    TERM4 -16, 1
    esp.andq            q1, q5, q7
    // Green
    COLUMNS a1, t4
    BLEND2
    esp.movx.w.sar      s0                  // 9
    TERM4 16, 0
    esp.andq            q5, q5, q3
    esp.orq             q0, q0, q5
    TERM4 -16, 1
    esp.andq            q5, q5, q3
    esp.orq             q1, q1, q5
    // Blue
    COLUMNS a2, t5
    BLEND2
    esp.movx.w.sar      s1                  // 14
    TERM4 16, 0
    esp.orq             q0, q0, q5
    TERM4 -16, 1
    esp.orq             q1, q1, q5
    // Pixel order: q0 = (P0, P1) of blocks 0-3, q1 their high halves.
    esp.vzip.16         q0, q1
    esp.vunzip.32       q0, q1
  .if \swap
    esp.andq            q1, q1, q2
    esp.orq             q0, q0, q1
    esp.vunzip.8        q0, q1              // q1 = q0 byte-swapped
    esp.vzip.8          q1, q0
    esp.vst.128.ip      q1, a5, 16
  .else
    esp.vst.128.ip      q0, a5, 16
  .endif
.endm

    .align  2
    .global globe_expand2_pie
    .type   globe_expand2_pie, @function
globe_expand2_pie:
    blez    a3, 9f
    addi    sp, sp, -16
    sw      s0, 12(sp)
    sw      s1, 8(sp)
    addi    t3, a0, 4
    addi    t4, a1, 4
    addi    t5, a2, 4
    mv      a7, a3
    li      a3, 1
    li      t6, 3
    li      s0, 9
    li      s1, 14
    addi    a4, a4, 32
    esp.vld.128.ip      q7, a4, 16          // 0xF800
    esp.vld.128.ip      q3, a4, 16          // 0x07E0
    esp.vld.128.ip      q2, a4, -64         // 0x00030003; a4 at t0
    beqz    a6, 2f
1:
    QUAD2   1
    addi    a7, a7, -1
    bnez    a7, 1b
    j       3f
2:
    QUAD2   0
    addi    a7, a7, -1
    bnez    a7, 2b
3:
    lw      s0, 12(sp)
    lw      s1, 8(sp)
    addi    sp, sp, 16
9:
    ret
    .size   globe_expand2_pie, .-globe_expand2_pie

// ---------------------------------------------------------------------------------------------
// void globe_lerp8_pie(const int16_t* top, const int16_t* bot, int fy, int octs, int32_t* out);
//
// lerpColumns for 8 * octs columns: out[i] = (top[i] << 8) + (bot[i] - top[i]) fy, as
// top[i] (256 - fy) + bot[i] fy - the same whole number - with 16 x 16 -> 32-bit multiplies
// (the products and their sum fit easily for fy 0..256). top and bot any 2-byte alignment,
// out 16-byte aligned. Reads up to 30 bytes past each input's last column.
// ---------------------------------------------------------------------------------------------
    .align  2
    .global globe_lerp8_pie
    .type   globe_lerp8_pie, @function
globe_lerp8_pie:
    blez    a3, 9f
    addi    sp, sp, -16
    li      t0, 256
    sub     t0, t0, a2
    sh      t0, 0(sp)
    sh      a2, 2(sp)
    mv      t3, sp
    esp.vldbc.16.ip     q6, t3, 2           // 256 - fy in every lane
    esp.vldbc.16.ip     q7, t3, 0           // fy
    li      t4, 0
    esp.movx.w.sar      t4                  // the products unshifted
1:
    esp.ld.128.usar.ip  q0, a0, 16
    esp.vld.128.ip      q1, a0, 0
    esp.src.q           q0, q0, q1          // top[i..i+7]
    esp.ld.128.usar.ip  q2, a1, 16
    esp.vld.128.ip      q3, a1, 0
    esp.src.q           q2, q2, q3          // bot[i..i+7]
    esp.vmul.s32.s16xs16 q4, q5, q0, q6     // top (256 - fy): q4 columns 0-3, q5 4-7
    esp.vmul.s32.s16xs16 q0, q1, q2, q7     // bot fy
    esp.vadd.s32        q4, q4, q0
    esp.vadd.s32        q5, q5, q1
    esp.vst.128.ip      q4, a4, 16
    esp.vst.128.ip      q5, a4, 16
    addi    a3, a3, -1
    bnez    a3, 1b
    addi    sp, sp, 16
9:
    ret
    .size   globe_lerp8_pie, .-globe_lerp8_pie

// ---------------------------------------------------------------------------------------------
// void globe_fill8_pie(uint16_t* dst, int octs, uint32_t vv);
//
// fill565 for 8 * octs pixels from dst (16-byte aligned): vv (the pixel twice) in every lane,
// stored 16 bytes at a time, four to a turn (a 64-byte cache line) and then the rest.
// ---------------------------------------------------------------------------------------------
    .align  2
    .global globe_fill8_pie
    .type   globe_fill8_pie, @function
globe_fill8_pie:
    blez    a1, 9f
    addi    sp, sp, -16
    sw      a2, 0(sp)
    mv      a3, sp
    esp.vldbc.32.ip     q0, a3, 0           // vv in all four lanes
    addi    sp, sp, 16
    andi    a4, a1, 3
    srli    a5, a1, 2
    beqz    a5, 2f
1:
    esp.vst.128.ip      q0, a0, 16
    esp.vst.128.ip      q0, a0, 16
    esp.vst.128.ip      q0, a0, 16
    esp.vst.128.ip      q0, a0, 16
    addi    a5, a5, -1
    bnez    a5, 1b
2:
    beqz    a4, 9f
3:
    esp.vst.128.ip      q0, a0, 16
    addi    a4, a4, -1
    bnez    a4, 3b
9:
    ret
    .size   globe_fill8_pie, .-globe_fill8_pie

#endif
