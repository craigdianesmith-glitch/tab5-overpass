// The sky dome's drawing (DESIGN.md 7.2) as a few tight loops straight into a raw RGB565 frame,
// with no M5GFX in them: the stars and the constellation lines' points projected onto the dome,
// the disc and its background filled, the lines and the 30/60-degree rings drawn, the stars
// stamped. Each loop is C here (sky_kernels.cpp: the reference, and what the host runs) and,
// on the Tab5 with -DSKY_ASM, ESP32-P4 assembly (sky_kernels_p4.S: the FPU for the projection,
// PIE for the fill) that gives the same bits; tools/sky_pie_check compares the two under qemu.
//
// The frame: screen pixel (x, y) - landscape, as the user sees it - is
//     base[x * xStride + y * yStride]
// with signed strides in pixels, so the same kernels draw into the DSI panel's own portrait
// page (Tab5 the usual way up: base = page + 1279 * 720, xStride = -720, yStride = 1; turned end
// for end: base = page + 719, xStride = 720, yStride = -1) or an ordinary row-major canvas
// (base = buffer, xStride = 1, yStride = width). Only pixels inside the clip [x0, x1) x [y0, y1)
// (screen coordinates) are written. Colours are written as they are given (native RGB565 for
// the panel's page); only the stars' tables are blended, and plotStars swaps their bytes
// itself if asked.
//
// DomeRenderer puts the kernels together for a whole frame: prepare() once a frame (projection,
// the horizon cut, everything sorted into bands of 32 screen columns: one band is 32 rows of the
// panel's page, 38 KB, so it stays in the cache while its fill, lines and stars go in), then
// draw() for any part of the dome - all of it, or a part per core.
#pragma once

#include <cstddef>
#include <cstdint>

#include "sky.h"

namespace sky {

// With -DSKY_ASM on the P4: false sends every kernel to its C twin, to compare on the device.
// Elsewhere it changes nothing.
extern bool useAsm;

namespace kernels {

// Where a kernel draws (see above). The strides are in pixels; base + any pixel inside the clip
// must be inside the frame.
struct Target {
    uint16_t* base = nullptr;
    int xStride = 1, yStride = 0;
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// --- Projection -------------------------------------------------------------------------------
// The constants for one frame: the J2000 -> horizon matrix with the int16 scale folded in, its
// east row negated when the dome has east on the left and its north row negated (screen y runs
// down), so that  X = g(up) east' + cx,  Y = g(up) north' + cy;  and g, the azimuthal
// equidistant projection's pixels per unit of horizontal distance in 1/16 pixels,
//     g(z) = 16 R (2/pi) acos(z) / sqrt(1 - z^2),
// as a degree-6 polynomial in z = the altitude's sine (within 3e-6 of it over the visible half,
// 0.001 px at the horizon; no square root, division or arctangent per point).
struct ProjParams {
    float m[9];
    float c[7];       // g's coefficients, c[0] + c[1] z + ... + c[6] z^6
    float cx16, cy16; // the zenith, in 1/16 pixels
};
ProjParams projParams(const Mat3f& j2000ToHorizon, const Dome& d);

// One point's projection, operation by operation as the kernels do it: (X, Y) in 1/16 pixels and
// the altitude's sine. For tests and the odd single point.
void projectOne(const ProjParams& p, int16_t x, int16_t y, int16_t z, float& X, float& Y, float& up);

// A star above the horizon: where it lands in 1/16 pixels (truncated: pixel = x16 >> 4), and its
// V * 20 and B-V * 50 from the catalogue.
struct StarHit {
    int16_t x16, y16;
    int8_t mag20, bv50;
    int16_t spare;    // not written
};
// The stars s[0, n) that are above the horizon (up >= 0), in order, into out; returns how many.
// out must hold n (the assembly stores each star before it knows whether to keep it).
int projectStars(const ProjParams& p, const StarRecord* s, int n, StarHit* out);

// n points (StarRecord-shaped: only x, y, z are read) into xy[i] = x16 | y16 << 16, or kHidden
// for a point below the horizon.
constexpr uint32_t kHidden = 0x80008000u;
void projectPoints(const ProjParams& p, const StarRecord* v, int n, uint32_t* xy);

// --- The disc ---------------------------------------------------------------------------------
// Each screen column x of the clip, from y0 to y1: `outside` except [lo, end) (clipped), which
// is `inside`; spans[i] is column t.x0 + i's. The assembly needs yStride = +1 or -1 (a column is
// then a run of memory, stored 16 bytes at a time); any other frame takes the C.
struct Span {
    int16_t lo, end;
};
void fillColumns(const Target& t, const Span* spans, uint16_t outside, uint16_t inside);

// --- Lines ------------------------------------------------------------------------------------
// A segment between two points in 1/16 pixels, both inside [0, 32767] and on a screen at most
// 2,000 pixels tall. Its pixels: the two end points' own pixels (x >> 4, y >> 4), and between
// them one pixel per column (or per row, whichever way it is longer) at that column's centre,
// x * 16 + 8, the line's height there rounded down. So consecutive segments share their joint's
// pixel, and a segment is the same pixels whichever way round it is given.
struct Segment {
    int16_t x0, y0, x1, y1;
};
void drawSegments(const Target& t, const Segment* s, int n, uint16_t colour);

// --- Stars ------------------------------------------------------------------------------------
// How a star of each magnitude looks, by mag20 + 128: the low byte is the stamp - 0 a pixel,
// 1 a cross, 2..4 a disc of that radius (dx^2 + dy^2 <= r^2 + r) - and the high byte a pixel's
// weight 0..32 (its colour is bg + (colour - bg) * weight / 32; a cross's arms take 16).
struct StarPaint {
    const uint16_t* look = nullptr;    // 256 entries
    const uint16_t* colour = nullptr;  // 256 RGB565, by bv50 + 128
    uint16_t bg = 0;                   // the sky's colour, RGB565
    uint16_t swap = 0;                 // 1: write the pixels high byte first (M5Canvas's order)
};
constexpr int kPixel = 0, kCross = 1;
void plotStars(const Target& t, const StarHit* s, int n, const StarPaint& p);

// dst + (src - dst) * w / 32 in all three channels at once, w 0..32 (both twins' blend).
inline uint16_t blend565(uint16_t dst, uint16_t src, uint32_t w) {
    const uint32_t d = (dst | ((uint32_t)dst << 16)) & 0x07E0F81Fu;
    const uint32_t s = (src | ((uint32_t)src << 16)) & 0x07E0F81Fu;
    const uint32_t r = (d + (((s - d) * w) >> 5)) & 0x07E0F81Fu;
    return (uint16_t)(r | (r >> 16));
}

// The C twins, always: on the P4 with -DSKY_ASM the functions above are assembly and these the
// reference it is checked against; elsewhere the functions above are these.
int projectStarsC(const ProjParams& p, const StarRecord* s, int n, StarHit* out);
void projectPointsC(const ProjParams& p, const StarRecord* v, int n, uint32_t* xy);
void fillColumnsC(const Target& t, const Span* spans, uint16_t outside, uint16_t inside);
void drawSegmentsC(const Target& t, const Segment* s, int n, uint16_t colour);
void plotStarsC(const Target& t, const StarHit* s, int n, const StarPaint& p);

}  // namespace kernels

// --- The dome, drawn by the kernels -------------------------------------------------------------
struct DomeColours {
    uint16_t outside = 0;  // the square around the disc
    uint16_t sky = 0;      // the disc
    uint16_t border = 0;   // the horizon's ring
    uint16_t rings = 0;    // the 30 and 60 degree rings (zoomed in, the zenith's cross too)
    uint16_t lines = 0;    // constellation lines
    uint16_t fineRings = 0;  // zoomed in (setView's fine): the 15, 45 and 75 degree rings
};

// Which stamp a star gets (the sky dome's own rules, moved here from SkyDomeScreen): brighter
// than discMag a disc (radius 4 brighter than disc4Mag, 3 brighter than disc3Mag, else 2); then
// a cross down to crossBelowLimit magnitudes above the sky's limit; the rest one pixel, mixed
// into the sky by 0.7 + 0.3 starLevel(mag, limit).
struct StarLook {
    float discMag = 2.5f, disc4Mag = 0.5f, disc3Mag = 1.5f, crossBelowLimit = 1.2f;
};

class DomeRenderer {
public:
    using AllocFn = void* (*)(size_t);
    using FreeFn = void (*)(void*);

    // The dome and the screen square [x, x + w) x [y, y + h) it owns: draw() fills all of it
    // (outside the disc with colours.outside). The constellation lines are cut into great-circle
    // pieces of at most 4 degrees here, once. columnBands: sort the work into bands of 32 screen
    // columns (the panel's portrait page: a column is a row of memory) rather than 32 rows (a
    // row-major canvas). alloc/release (malloc/free when null) give every buffer, 84 KB in all at
    // Bortle 5 and 101 KB in a dark sky (bytes()); internal RAM saves their PSRAM misses.
    DomeRenderer(const Dome& d, int x, int y, int w, int h, bool columnBands = true, AllocFn alloc = nullptr,
                 FreeFn release = nullptr);
    ~DomeRenderer();
    DomeRenderer(const DomeRenderer&) = delete;
    DomeRenderer& operator=(const DomeRenderer&) = delete;

    bool ok() const { return ok_; }

    // The dome the frames after this project with (DESIGN.md 7.2, "Zoom"): the constructor's (the
    // whole sky, the default), or that one magnified and moved (sky::viewDome) - the square stays
    // where it is. A view other than the constructor's has its disc and rings worked out again
    // here in float (the constructor's in double are kept for it), only the pieces of the rings
    // that come near the square, and fine adds the 15, 45 and 75 degree rings and a cross at the
    // zenith. Drawing such a view, the kernels work in coordinates with the square's centre at
    // (1024, 1024), so that whatever is near the square fits their 1/16-pixel int16s however far
    // off the zenith or the horizon is: what projects further off than the longest line piece is
    // dropped by prepare(). The pixels are the kernels' whatever the view (C or assembly).
    void setView(const Dome& view, bool fine = false);

    // Once a frame: the stars brighter than limitMag and the lines, projected (the kernels),
    // cut at the horizon and sorted into bands. swap: the frame keeps pixels high byte first.
    void prepare(const Mat3f& j2000ToHorizon, float limitMag, const DomeColours& colours, bool swap = false,
                 const StarLook& look = StarLook());
    // The part of the square inside t's clip (all of it, a band, half of it for each core: the
    // pixels are the same however it is cut). const: two cores may draw at once.
    void draw(const kernels::Target& t) const;

    // What one page holds of the sky: the frame last drawn into it by drawOver(), kept so that the
    // next frame there can take out just what that one drew instead of filling the square again
    // (the fill's 720 KB is the dome's floor on the Tab5: 11.5 ms of PSRAM traffic). Some 10-25 KB
    // a page through its own allocation functions (PSRAM will do: read and written once a frame).
    class PageMemory {
    public:
        explicit PageMemory(AllocFn alloc = nullptr, FreeFn release = nullptr);
        ~PageMemory();
        PageMemory(const PageMemory&) = delete;
        PageMemory& operator=(const PageMemory&) = delete;
        // The page was written by something else (a flush into it): the next drawOver is whole.
        void forget() { valid_ = false; }
        bool valid() const { return valid_; }
        size_t bytes() const;

    private:
        friend class DomeRenderer;
        template <class T>
        struct Arr {
            T* p = nullptr;
            int n = 0, cap = 0;
        };
        template <class T>
        bool take(Arr<T>& a, const T* src, int n);
        AllocFn alloc_;
        FreeFn release_;
        bool valid_ = false;
        DomeColours colours_{};
        bool swap_ = false;
        int ox_ = 0, oy_ = 0;
        uint16_t look_[256];
        Arr<kernels::Span> spans_;
        Arr<kernels::StarHit> stars_;
        Arr<kernels::Segment> lines_, border_, rings_, fine_;
        Arr<int> starSt_, linesSt_, borderSt_, ringsSt_, fineSt_;
    };
    struct Rect {
        int x0, y0, x1, y1;  // screen pixels [x0, x1) x [y0, y1)
    };
    // The whole square into t (t's clip must hold it) over what m says the page holds: m's stars,
    // lines and rings taken out (those well inside this frame's disc drawn again in the sky's
    // colour, the rest by filling their boxes), the disc's edge moved where it moved, `repairs` -
    // where the caller drew over the sky in that frame (its labels, the track) - filled with the
    // background; then this frame's rings, lines and stars. Drawn whole (as draw()) instead when m
    // holds nothing or the colours or byte order changed. m then holds this frame. The pixels are
    // draw()'s either way (test_sky, tools/sky_pie_check); true when it was drawn whole.
    bool drawOver(const kernels::Target& t, PageMemory& m, const Rect* repairs, int nRepairs) const;

    int starsShown() const { return starsShown_; }        // above the horizon
    int segmentsShown() const { return segmentsShown_; }  // line pieces drawn (rings apart)
    int pointCount() const { return nPoints_; }           // line points projected a frame
    size_t bytes() const;                                  // everything it holds

    static constexpr int kBandShift = 5;  // 32 columns (or rows) a band

private:
    template <class T>
    struct Buf {
        T* p = nullptr;
        int cap = 0;
    };
    template <class T>
    bool grow(Buf<T>& b, int n, bool slack = true);
    template <class T>
    bool growKeep(Buf<T>& b, int n);
    template <class T>
    void drop(Buf<T>& b);
    int bandOf(int v) const;  // v in screen coordinates
    void bucketSegments(const kernels::Segment* in, int n, Buf<kernels::Segment>& out, Buf<int>& start);
    bool inWindow(int x16, int y16) const {
        return x16 >= wx0_ * 16 && x16 < (wx1_ + 1) * 16 && y16 >= wy0_ * 16 && y16 < (wy1_ + 1) * 16;
    }
    int nearRing(float cx, float cy, float r, int at);  // a zoomed ring's pieces into zTmp_ from at
    // draw()'s and drawOver()'s parts: t moved into a view's coordinates (origin ox, oy); this
    // frame's rings, lines and stars in band b; the background back in a screen rectangle.
    static kernels::Target toView(const kernels::Target& t, const kernels::Target& bt, int ox, int oy);
    void drawBand(const kernels::Target& vt, int b) const;
    void fillRect(const kernels::Target& vt, int x0, int y0, int x1, int y1) const;
    void remember(PageMemory& m) const;
    bool push(Buf<kernels::Segment>& b, int& n, const kernels::Segment& s) {
        if (n >= b.cap && !growKeep(b, n + 1)) return false;
        b.p[n++] = s;
        return true;
    }

    Dome dome_;
    int x_, y_, w_, h_;
    bool columns_;
    int bands_ = 0;
    AllocFn alloc_;
    FreeFn release_;
    bool ok_ = false;

    // Built once.
    Buf<StarRecord> points_;       // the lines' points, J2000, 4 degrees apart at most
    Buf<uint16_t> runFirst_;       // per constellation segment: its first point and count
    Buf<uint8_t> runCount_;
    int nPoints_ = 0, nSegments_ = 0;
    Buf<kernels::Span> spans_;     // per screen column (columnBands) or row: the disc
    Buf<kernels::Segment> border_, rings_;  // sorted into bands
    Buf<int> borderStart_, ringsStart_;
    uint16_t colourTab_[256];
    // The view (setView): the constructor's dome, or one zoomed (zoomed_: the z buffers drawn, in
    // coordinates that are the screen's less (ox_, oy_)); the window [wx0_, wx1_] x [wy0_, wy1_]
    // (the view's pixels) that a frame's stars and line pieces must be in to be kept.
    Dome view_;
    bool zoomed_ = false;
    int ox_ = 0, oy_ = 0;
    int wx0_ = 0, wy0_ = 0, wx1_ = 0, wy1_ = 0;
    Buf<kernels::Span> zSpans_;
    Buf<kernels::Segment> zBorder_, zRings_, zFine_, zTmp_;
    Buf<int> zBorderStart_, zRingsStart_, zFineStart_;
    int zFineCount_ = 0;
    static constexpr int kStarChunk = 256;  // zoomed, the stars projected this many at a time
    Buf<kernels::StarHit> zChunk_;
    // Each frame.
    kernels::ProjParams params_;
    Buf<kernels::StarHit> hits_, stars_;
    Buf<int> starStart_;
    Buf<uint32_t> xy_;
    Buf<kernels::Segment> raw_, lines_;
    Buf<int> linesStart_;
    uint16_t look_[256];
    float lookLimit_ = -100;
    StarLook lookFor_;
    DomeColours colours_;
    bool swap_ = false;
    int starsShown_ = 0, segmentsShown_ = 0;
};

}  // namespace sky
