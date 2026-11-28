// The globe renderer's per-pixel loops, kept small and apart from the rest so that the P4
// can have assembly (PIE) versions with these C functions as their twins. Everything a
// loop needs comes in its arguments; nothing here allocates or keeps state.
//
// The Earth is drawn in three steps per frame (globe.cpp, earthGrid):
//   1. shadeSpan    - rays every S pixels along a grid row: colour per ray (float maths, land
//                     lookup); the costly part, ~S^2 times rarer than pixels.
//   2. lerpColumns  - per pixel row: every grid column's colour blended between the grid
//                     rows above and below.
//   3. expandRow565 - per pixel row: the columns blended across each S-pixel block, ordered
//                     dither, packed to RGB565, stored.
// fill565 writes the background either side.
#pragma once

#include <cstdint>

#include "globe.h"

namespace globe {
namespace kernels {

// Colours in RGB565 steps: r and b 0..31, g 0..63.
struct Steps {
    float r, g, b;
};

// The Earth texture as the shading reads it (docs/EARTH_TEXTURE.md): one level of earth.bin,
// set up once a frame by globe.cpp from Style::earth. level null: the flat colours.
enum : uint32_t { kTexRelief = 1, kTexLights = 2, kTexGlint = 4 };
struct TexParams {
    const uint8_t* level = nullptr;  // the level's face 0, its first stored texel (the border's corner)
    int32_t faceBytes = 0;           // between faces
    int32_t rowBytes = 0;            // between stored rows: 4 (N + 2)
    int32_t n = 0;                   // texels along a face's edge (N)
    float warpC0 = 1.2f, warpC1 = -0.2f;
    const float* relief = nullptr;   // the relief table: 256 x (alpha, beta, land, 0)
    uint32_t flags = 0;              // kTexRelief | kTexLights | kTexGlint
    float reliefGain = 1.0f;         // G (EARTH_TEXTURE.md 6)
    float darkest = 0.25f;           // the relief's floor on the brightness
    Steps nightMul;                  // the day colour's share at night, per channel
    Steps lightColour;               // the lights' colour, 0..1 (times the gain below)
    float lightGain = 0.9f;
    Steps glintColour;               // the glint's colour, 0..1
    float glintMin = 0.6f;           // the reflected ray's cosine to the Sun below which no glint
    // The limb with the texture (EARTH_TEXTURE.md 6.1): the atmosphere's haze w = haze edge^12 and
    // the darkening (1 - limbDark edge^4) (1 - w), edge the sin^2 of the view's angle to the
    // ground: the haze only near the rim, the disc's middle clear. (The flat colours keep their
    // edge^3 / 2 and 0.3 edge^2.)
    float haze = 0.5f, limbDark = 0.25f;
};

// What a textured ray leaves for the texture's per-pixel detail (detailBlocks): its place on the
// face it hit (32nds of a texel, as the fetch's iu and iv), its bilinear green (32nds of a step),
// the texture colour's share in its colour (32nds: 64 the colour as fetched, 2 br) and the face,
// 4 f (kNoFace: off the Earth, all else 0).
struct TexRay {
    uint16_t iu, iv, g;
    uint8_t m, face;
};
constexpr uint8_t kNoFace = 0xFF;

// Level `level` (0 or 1) of earth.bin (the whole file, header first) into tp's place fields (level,
// faceBytes, rowBytes, n, the warp, relief); the look's fields are left as they are. False for a
// file this code doesn't read or a level it hasn't. texel0: level 0's texel at a face's centre, in
// Earth radii; levels: how many the file has.
bool texLevel(const uint8_t* file, int level, TexParams& tp, float* texel0 = nullptr, int* levels = nullptr);

// What shading a ray needs. Frame constants first, then the current grid row's. The ray at
// u (= (x - cx) / 2F) on the row is d = A + right2 u - fwd u^2 (stereographic, unnormalised,
// |d| = 1 + u^2 + v^2), from the eye E; the Earth is the unit sphere.
struct ShadeParams {
    TexParams tex;     // the Earth texture, or none (tex.level null)
    Vec3f E, right2, fwd, sun, satDir;
    float K1;          // |E|^2 - 1
    float invGlow;     // 1 / (glow radius^2 - 1)
    float cosFoot;     // the footprint's cos(angular radius); > 1 for no fill
    float tw, invTw;   // the terminator's half width (sin) and 0.5 / tw
    float landScale;   // 1/65536 with land, 0 without
    float eR, eF;      // E.right2, E.fwd
    Steps nO, dN, dO, dD;  // night ocean, night land - ocean, day ocean, day land - ocean
    Steps atm, space, footAdd;
    // The row:
    Vec3f A;           // fwd (1 - v^2) + up 2v
    float eA, v2;      // E.A, v^2
};

// n rays at u = u0 + du i, i = 0 .. n-1: each colour (Earth, glow or space) as RGB565 steps
// * 64, clamped to 31 * 64 and 63 * 64. The sums are written out operation by operation in
// globe_kernels.cpp (fused multiply-adds where it says fma, and nowhere else: the file is built
// with fp-contract off), so that the P4's assembly twin (globe_kernels_fpu.S) can repeat them
// exactly; the host's results are the same bits too. With p.tex.level set, the surface is the
// Earth texture's (its bilinear colour, relief lit by the Sun, lights at night, the Sun's glint);
// without, the flat colours by the land mask, as before the texture.
// rays: with the texture, each ray's TexRay too (null: not wanted; ignored without the texture).
void shadeSpan(const ShadeParams& p, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b,
               TexRay* rays = nullptr);

// --- The texture's per-pixel detail (EARTH_TEXTURE.md 6.2) ---------------------------------------
// Rays every 4 pixels see a texel smaller than that only now and then: towards the limb and the
// horizon the texture came out blurred and blocky. Where a 4 x 4 block's texels are small on the
// screen, detailBlocks() draws its pixels again: the block's blend (expandRow565's, the same
// values) plus the texture's detail - its green, bilinear at each pixel's own place, less the
// rays' green blended - times the share the rays' colour gives the texture, added to green and
// half of it to red and blue (the same amount of light in each), each channel clamped. The
// lighting stays the rays' (it changes slowly); only the texture's lightness is per pixel.
//
// A block (globe.cpp sets them up from the rays' TexRay): the place on the face (iu, iv, 32nds of
// a texel) and the rays' green (y, 1/2^15 of a step) at pixel (k, r) are a + k ak + r ar + k r akr,
// m the texture's share (TexRay::m's).
struct DetailBlock {
    const uint8_t* face;   // the face's first stored texel
    uint16_t* px;          // the block's first pixel (block row's row 0)
    int32_t col;           // its left column in DetailArgs::cols
    int32_t m;             // 0..255
    int32_t iu, iuK, iuR, iuKR;
    int32_t iv, ivK, ivR, ivKR;
    int32_t y, yK, yR, yKR;
};
struct DetailArgs {
    const DetailBlock* blocks;
    int32_t n;
    // The blend's columns (steps * 2^14, lerpColumns'): channel c (r, g, b) of pixel row r at
    // cols + c * chanStride + r * rowStride.
    const int32_t* cols;
    int32_t chanStride, rowStride;
    int32_t rowBytes;      // the texture's rows
    int32_t stride;        // the frame's, pixels
    int32_t r0, rows;      // the block row's pixel rows drawn: r0 .. r0 + rows - 1 (of 0..3)
    int32_t swap;          // the frame keeps pixels high byte first
    int32_t th[4][4];      // the dither, as expandRow565's th, by row and x & 3
};
void detailBlocks(const DetailArgs& a);

// out[i] = (top[i] << 8) + (bot[i] - top[i]) * fy, i in [0, n); fy 0..256. Grid colours
// (6 bits of fraction) to 14 bits of fraction.
void lerpColumns(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out);

// One pixel row from the blended columns: block bx in [bxa, bxb) covers pixels [bx S, bx S + S)
// (clipped to width), each pixel k of it (k + 0.5) / S of the way from column bx to bx + 1.
// th[x & 3] (th has 8 entries, the 4 repeated) is added before taking the top bits, for an
// ordered dither. S is 2 or 4. swap: the frame keeps pixels high byte first (M5Canvas).
void expandRow565(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                  const int32_t th[8], bool swap, uint16_t* row);

// n pixels of v (already in the frame's byte order).
void fill565(uint16_t* dst, int n, uint16_t v);

// One block row of the grid with S = 4, both steps above in one: for each of its pixel rows
// r < rows (1..4, fy = 32 + 64 r), lerpColumns of the grid rows' columns [bxa, bxb] - each grid
// row's three channels `chan` int16s apart (r, g, b) - and expandRow565 of blocks [bxa, bxb)
// with th[r] into row r at out + r * stride (pixels). work: kWork4 int32 of scratch (any
// alignment). For frames up to kMaxWidth4 pixels wide. The assembly works the columns of all
// four rows out together (row r + 1's is row r's plus 64 (bot - top), the same whole numbers)
// and blends across the blocks from them, so there is one call a block row, not six a pixel row.
// Afterwards (C or assembly) the work holds the rows' columns: channel c (r, g, b) of row r, from
// column bxa, at rows4Cols(work) + (4 c + r) kWorkCols4.
constexpr int kWorkCols4 = 192, kWork4 = 3 * 4 * kWorkCols4 + 4 + 4 * 28, kMaxWidth4 = 736;
inline int32_t* rows4Cols(int32_t* work) { return reinterpret_cast<int32_t*>(((uintptr_t)work + 15) & ~(uintptr_t)15); }
void blockRow4(const int16_t* top, const int16_t* bot, int chan, int bxa, int bxb, int width, int rows,
               const int32_t th[4][8], bool swap, uint16_t* out, int stride, int32_t* work);

// The pixels of an antialiased line (globe.cpp's drawLine, after its clipping and set-up),
// along its major axis: for each i in [i0, i1) the line's centre is yc = y0 + slope (i + xoff)
// (one fma) across it, and each pixel j from floor(yc - hw) to floor(yc + hw) is blended with
// colour by its covered length cov: a = (int)(cov alpha32 + 0.5) 32nds, a >= 32 the colour
// itself. steep: i is the row and j the column, else the other way round. Only the pixels in
// columns [0, w) and rows [ylo, yhi) are drawn (a band of the frame: 0 <= ylo, yhi <= the
// frame's height); the rest are left alone. Frames of more than 2^24 pixels a side are not
// supported.
struct LineSpan {
    uint16_t* px;
    int stride, w;     // in pixels
    int ylo, yhi;      // the rows drawn
    int i0, i1;
    float y0, xoff, slope, hw, alpha32;
    uint16_t colour;  // RGB565, not byte-swapped
    bool swap;        // the frame keeps pixels high byte first
    bool steep;
};
void lineSpan(const LineSpan& l);

// The C versions of the seven above, always: on the P4 with -DGLOBE_PIE the seven above are
// assembly - lerpColumns, expandRow565, fill565 and blockRow4 in PIE (globe_kernels_pie.S)
// wherever the alignment allows, shadeSpan (flat or textured) and lineSpan in scalar floating
// point (globe_kernels_fpu.S), detailBlocks in scalar integer (globe_kernels_detail.S) - and these
// are the reference it is checked against (tools/globe_pie_check); elsewhere the seven above are
// these.
void shadeSpanC(const ShadeParams& p, float u0, float du, int n, int16_t* r, int16_t* g, int16_t* b,
                TexRay* rays = nullptr);
void detailBlocksC(const DetailArgs& a);
void lerpColumnsC(const int16_t* top, const int16_t* bot, int fy, int n, int32_t* out);
void expandRow565C(const int32_t* r, const int32_t* g, const int32_t* b, int S, int bxa, int bxb, int width,
                   const int32_t th[8], bool swap, uint16_t* row);
void fill565C(uint16_t* dst, int n, uint16_t v);
void lineSpanC(const LineSpan& l);
void blockRow4C(const int16_t* top, const int16_t* bot, int chan, int bxa, int bxb, int width, int rows,
                const int32_t th[4][8], bool swap, uint16_t* out, int stride, int32_t* work);

// With -DGLOBE_PIE: false sends all seven to the C (a switch for checking the device's output;
// on by default). Without GLOBE_PIE it changes nothing.
extern bool usePie;

// dst + (src - dst) * a / 32 for all three channels at once; a 0..32.
inline uint16_t blend565(uint16_t dst, uint16_t src, uint32_t a) {
    const uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07E0F81Fu;
    const uint32_t s = (src | ((uint32_t)src << 16)) & 0x07E0F81Fu;
    const uint32_t r = (d + (((s - d) * a) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(r | (r >> 16));
}

// The land mask (tools/gen_coastlines.py's cube map): bilinear land fraction 0..65536 under
// a unit vector, and the nearest cell's bit.
int landCoverage(Vec3f n);
int landBit(Vec3f n);

}  // namespace kernels
}  // namespace globe
