// The satellite's-view globe (docs/DESIGN.md 7.4): the Earth seen from a satellite, drawn
// into an RGB565 frame buffer. Plain C++17 with no Arduino, M5 or ESP code, so it builds on
// the host (tools/render_globe.cpp, test/test_globe) and on the Tab5.
//
// Two halves:
//   - globe_scene.h: buildScene() turns lib/astro's satellite, observer and time (double
//     precision) into a Scene, once a frame or once a second.
//   - this header: render() draws a Scene through a View into a Frame, in single precision
//     only (the ESP32-P4's FPU has no doubles), and the camera maths touch input needs.
//
// Frame: Earth-fixed (ECEF) axes, x to 0N 0E, y to 0N 90E, z to the north pole, lengths in
// Earth radii (kEarthRadiusKm), the Earth drawn as a sphere of radius 1.
#pragma once

#include <cmath>
#include <cstdint>

namespace globe {

constexpr float kEarthRadiusKm = 6371.0f;  // the drawn sphere: the Earth's mean radius
constexpr float kPi = 3.14159265358979f;
constexpr float kDeg = kPi / 180.0f;

struct Vec3f {
    float x = 0, y = 0, z = 0;
};
inline Vec3f operator+(Vec3f a, Vec3f b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3f operator-(Vec3f a, Vec3f b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3f operator*(Vec3f a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float dot(Vec3f a, Vec3f b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3f cross(Vec3f a, Vec3f b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3f a) { return std::sqrt(dot(a, a)); }
inline Vec3f normalize(Vec3f a) {
    const float l = length(a);
    return l > 0 ? a * (1.0f / l) : a;
}
// A direction from geocentric latitude and longitude, degrees (east positive).
Vec3f fromLatLon(float latDeg, float lonDeg);
void toLatLon(Vec3f dir, float& latDeg, float& lonDeg);

// The chase view's model for a NORAD number: the ISS (Zarya, 25544) and Tiangong (Tianhe, 48274)
// their own, the rest a generic satellite.
constexpr uint8_t kModelGeneric = 0, kModelIss = 1, kModelTiangong = 2;
inline uint8_t kModelFor(uint32_t norad) {
    return norad == 25544 ? kModelIss : norad == 48274 ? kModelTiangong : kModelGeneric;
}

// --- What is drawn -------------------------------------------------------------------------
constexpr int kMaxTrack = 512;

struct TrackPoint {
    Vec3f dir;          // the sub-point, a unit vector
    bool valid = false; // false where SGP4 failed: the track has a gap there
};

struct Scene {
    double jd = 0;           // the moment drawn (UTC Julian Date)
    bool satValid = false;   // false when the satellite's position is unknown
    Vec3f sat;               // the satellite, Earth radii (|sat| > 1)
    Vec3f satVel;            // its direction of travel over the ground (unit, ECEF)
    bool satSunlit = true;   // in sunlight (false: in the Earth's shadow)
    Vec3f sun = {1, 0, 0};   // unit vector to the Sun
    bool hasHome = false;
    Vec3f home;              // the observer's direction (unit)
    float gmstRad = 0;       // turns the star field with the sky
    // The chase view's model: 0 a generic satellite, 1 the ISS, 2 Tiangong (buildScene() sets it
    // from the NORAD number: kModelFor()).
    uint8_t satModel = 0;

    // The ground track, -1 orbit to +1 orbit at even steps. Points [0, trackNow) are in the
    // past, [trackNow, trackCount) in the future; the line joins them through the current
    // sub-point. Kept between frames by buildScene(), which only works out new points.
    int trackCount = 0;
    int trackNow = 0;
    TrackPoint track[kMaxTrack];
    // buildScene()'s bookkeeping for reusing the track.
    uint32_t trackNorad = 0;
    double trackStepDays = 0;
    int64_t trackFirstIndex = 0;  // track[0] is at trackFirstIndex * trackStepDays
};

// How the user is looking.
//   Satellite: the satellite's view. The eye at the satellite, looking at the Earth's centre;
//     yaw and pitch turn the view about the satellite (positive yaw to the right, positive
//     pitch up, up to kMaxPanDeg); zoom pulls the eye back along the satellite's radial line
//     (1 = at the satellite, 3 = three times as far from the Earth's centre).
//   Chase: from outside. The eye kChaseDistance * zoom Earth radii from the satellite,
//     behind it and kChaseBasePitchDeg above, looking at it with the Earth turning below;
//     yaw takes the eye round the satellite (any angle), pitch up and down over it. The
//     satellite is drawn as a small model, lit by the Sun (dark in the Earth's shadow).
enum class ViewMode : uint8_t { Satellite, Chase };
struct View {
    ViewMode mode = ViewMode::Satellite;
    float yawDeg = 0, pitchDeg = 0, zoom = 1;
    // The optical centre moved down the frame this many pixels (the splash's low horizon: its
    // Earth drawn from outside with the horizon near the foot of the screen). 0: the centre.
    float shiftY = 0;
};
constexpr float kMaxPanDeg = 60.0f;
constexpr float kMinZoom = 1.0f, kMaxZoom = 12.0f;
constexpr float kChaseDistance = 0.06f;  // Earth radii at zoom 1, about 380 km
// 30 degrees above (18 until 28 Nov 2026: the Earth filled under half the screen); a finger
// tilts it from 5 below to 85 above, as before.
constexpr float kChaseBasePitchDeg = 30.0f, kChaseMinPitchDeg = -35.0f, kChaseMaxPitchDeg = 55.0f;
constexpr float kChaseHalfFovDeg = 32.0f;  // half the view across the shorter side
void clampView(View& v);

// Colours are RGB888 (0xRRGGBB); alphas 0..1.
struct Style {
    // The Earth is shaded by rays every S pixels and the pixels between blended (S 2 or 4), or
    // every pixel (S 1); shadeStep 3 is flat 3 x 3 blocks. shadeStep 0 picks the smallest of
    // 1, 2 and 4 that keeps the rays under maxEarthSamples (each a ray, land and light).
    int shadeStep = 0;
    int maxEarthSamples = 45000;
    bool blend = true;          // false: flat S x S blocks instead (cheaper, for a finger drag)
    bool stars = true, graticule = true, land = true, footprintFill = true;
    uint32_t space = 0x0b0f13;
    uint32_t oceanDay = 0x24557f, landDay = 0x4d6b52;
    uint32_t oceanNight = 0x0c1724, landNight = 0x172229;
    uint32_t atmosphere = 0x6fa6d6;
    float atmosphereKm = 90.0f;     // the glow's thickness above the limb
    float terminatorDeg = 6.0f;     // half the width of the soft day-night band
    uint32_t coast = 0xc3dbe8;      float coastAlpha = 0.6f;
    uint32_t grid = 0x9fb4c4;       float gridAlpha = 0.16f;
    uint32_t track = 0xf39c12;      float trackPastAlpha = 0.38f, trackFutureAlpha = 0.95f;
    uint32_t footprint = 0x7fd3ff;  float footprintAlpha = 0.75f;
    uint32_t home = 0xffffff, homeDot = 0x27ae60;
    uint32_t subPoint = 0xf39c12;
    uint32_t satellite = 0xffffff;

    // The Earth texture (docs/EARTH_TEXTURE.md): the whole of earth.bin where it can be read (the
    // mapped flash partition, or a copy), header first. nullptr, or a header this code doesn't
    // read: the flat colours above (oceanDay ... landNight, land), as before the texture. With it,
    // the surface's colour, relief and lights are the texture's, the rest (terminator, limb, glow,
    // footprint, lines) as without.
    const uint8_t* earth = nullptr;
    bool earthRelief = true;   // the ground's slopes lit by the Sun (by day; costs the most)
    bool earthLights = true;   // the towns' lights on the night side
    bool earthGlint = true;    // the Sun's reflection on water
    float reliefGain = 1.0f;   // the slopes' strength
    // The texture's coarser level once the rays are this many level-0 texels apart (or more) at
    // the ground nearest the eye: past one texel, level 0 only costs cache misses.
    float earthLevelTexels = 1.0f;
    // The lights' gain on the coarser level, against level 0's: its texels hold the square of the
    // mean square root of 16 of level 0's, so a town in one of them comes out 256 times fainter
    // and the night side dims as the view pulls back past the switch. 1: as the data has it
    // (tools/preview_earth.py's look).
    float farLightsGain = 3.0f;
    // With the texture, the coastlines and the graticule fade by day to this share of their alpha
    // (the 1:110m lines are crude over the imagery), across the terminator as the day colours come
    // in; at night they stay. 1: no fade.
    float coastDayAlpha = 0.2f, gridDayAlpha = 0.5f;
    // With the texture, the footprint's outline at night goes to this share of its alpha (across the
    // terminator, as the lines' day fade): the dark night side under a full-strength cyan ring read as
    // a glare at the rim. 1: no fade.
    float footprintNightAlpha = 0.5f;
    // The texture's lightness per pixel (docs/EARTH_TEXTURE.md 6.2) in the 4 x 4 blocks whose texels
    // are smaller than this many pixels on the screen (towards the limb and the horizon, where
    // rays 4 pixels apart miss them); the lighting stays per ray. 0: none (the colour per ray only,
    // as before 28 Nov 2026). Grids of S = 2 have none. 2: about +10 ms a daytime frame on the Tab5
    // by the model (4, every texel the rays miss: about +19 ms; DECISIONS.md, 28 Nov 2026).
    float earthDetailPx = 2.0f;

    // Live clouds over the Earth texture (docs/CLOUDS.md 6): a cloud map in clouds.bin's layout
    // (lib/clouds': its 64-byte header, then levels 0 and 1, as the device's CloudData keeps it),
    // drawn over the texture only, when the map's levels fit the texture's (level 0 the texture's N,
    // level 1 a quarter of it). nullptr: no clouds, the picture bit for bit as without. The map must
    // not change while a frame is drawn (CloudData's never do: a new one comes as a new pointer).
    const uint8_t* clouds = nullptr;
    // One more sample of the clouds a ray, towards the Sun: the ground in their shadows, and their
    // relief - cloud decks with texture at a low Sun (CLOUDS.md 6.2). Costs more: off by default.
    bool cloudShadows = false;
    // The clouds' opacity times this, 0..1 (the stale fade, CLOUDS.md 8: an old map shown fainter).
    float cloudOpacity = 1.0f;
    // With the texture on level 0, a ray's clouds come from the map's level 1 once the rays are this
    // many level-0 cloud texels apart on the ground where it lands (along the view: towards the limb and
    // the horizon), where level 0's would alias into stairs (CLOUDS.md 6.3).
    float cloudFarTexels = 1.5f;
};

// --- The camera ------------------------------------------------------------------------
// The lens is stereographic (a fisheye that keeps shapes): a direction theta off the view's
// axis lands 2 F tan(theta / 2) from the centre. From low orbits the Earth fills 140 degrees
// of the sky, which a flat (rectilinear) lens can only show stretched several times over at
// the edges, worse when panned; stereographic keeps the land's shapes, draws the Earth's
// outline as a circle wherever the view is turned, and agrees with a flat lens for distant
// views (high orbits, the eye pulled back).
struct Camera {
    Vec3f eye;                 // Earth radii, ECEF
    Vec3f right, up, fwd;      // the view's axes (unit)
    float focal = 1;           // F: pixels per radian at the centre
    float cx = 0, cy = 0;      // the optical centre on the screen
    int width = 0, height = 0;
};

// Satellite mode: the eye at the satellite (times the zoom), looking at the Earth's centre
// turned by yaw and pitch, north up; the focal length fits the Earth's disc to the shorter
// side of the screen at zoom 1 and shrinks the disc gently as the eye pulls back (to 60% at
// the far end). Chase mode: see View; the satellite's "up" (away from the Earth) up.
Camera makeCamera(const Scene& s, const View& v, int width, int height);

// Screen position of a point (Earth radii, ECEF); false when it is right behind the eye.
bool project(const Camera& c, Vec3f p, float& sx, float& sy);
// Whether a point on the Earth's surface (a unit vector) is on the side facing the eye.
bool facesEye(const Camera& c, Vec3f surface);
// The Earth's angular radius seen from the eye, radians, and its disc's radius on the
// screen, 2 F tan(angle / 2) (a circle of that size wherever the view is turned).
float earthAngularRadius(const Camera& c);
float discRadiusPx(const Camera& c);
// The point on the Earth under a screen position (a unit vector); false off the Earth.
bool screenToGlobe(const Camera& c, float sx, float sy, Vec3f& surface);

// Touch: a drag of (dx, dy) pixels moves the scene with the finger (satellite mode: look the
// other way; chase mode: the eye goes round the satellite, a screen's height of drag for
// 180 degrees); a pinch whose finger spacing grew by `scale` (now / before) moves the eye in.
void panByDrag(View& v, const Camera& c, float dxPx, float dyPx);
void zoomByPinch(View& v, float scale);

// --- Drawing ----------------------------------------------------------------------------
// An RGB565 frame buffer. swapBytes: each pixel stored high byte first, as M5GFX's sprites
// (M5Canvas) keep them. stride in pixels. Point `pixels` at a sub-rectangle to draw into one.
//
// turn: the frame holds the screen's picture turned a quarter, for drawing straight into a
// portrait panel's own framebuffer (Overpass's page mode, screen.h) so nothing is turned on its
// way there. 0: not turned. 1: screen (X, Y) is at frame (Y, Ws - X), Ws the screen's width (the
// frame's height): the screen's right is the frame's up. 3: at frame (Hs - Y, X), Hs the
// screen's height (the frame's width). In pixel centres: screen pixel (x, y) is frame pixel
// (y, Ws - 1 - x) or (Hs - 1 - y, x). width and height are the frame's own. The picture is the
// one a frame of the screen's size would hold, turned, but for the order of the Earth's 2x2 or
// 4x4 blocks and its dither, which follow the frame's rows.
struct PageMemory;
struct Frame {
    uint16_t* pixels = nullptr;
    int width = 0, height = 0, stride = 0;
    bool swapBytes = false;
    int turn = 0;
    // A frame buffer drawn into frame after frame (a panel page): what it is known to hold
    // already, so that its plain space is not written again (PageMemory, below). nullptr: every
    // pixel written, as for any buffer.
    PageMemory* memory = nullptr;
};
// The camera a frame is drawn with: makeCamera() for the screen, turned with the frame.
Camera frameCamera(const Scene& s, const View& v, const Frame& f);
// A frame position (a RenderInfo marker's) as a screen position, and back.
void frameToScreen(const Frame& f, float fx, float fy, float& sx, float& sy);
void screenToFrame(const Frame& f, float sx, float sy, float& fx, float& fy);

struct Marker {
    float x = 0, y = 0;
    bool visible = false;
};
struct RenderInfo {
    Marker home, subPoint, satellite;  // where the device can put labels
    float focalPx = 0, discRadiusPx = 0;
    int blockSize = 1;                 // the Earth's ray spacing this frame
    int earthLevel = -1;               // the texture's level drawn (-1: the flat colours)
    bool clouds = false;               // Style::clouds drawn over it (a map that fits, the texture on)
    uint32_t usEarth = 0, usStars = 0, usLines = 0, usTotal = 0;
    uint32_t earthSamples = 0, segments = 0;
};

// Draws the whole frame: space and the shaded Earth (every pixel written), then stars,
// graticule, coastlines, the coverage footprint, the ground track and the markers blended
// over it. Nothing is allocated. render() is renderEarth() over all rows, then
// renderOverlay().
void render(const Scene& s, const View& v, const Frame& f, RenderInfo* info = nullptr, const Style* style = nullptr);

// The two halves, for sharing the Earth between the P4's two cores: renderEarth() for rows
// [0, h/2) on one core and [h/2, h) on the other (a block row belongs to the band holding
// its first row; split at a multiple of 12 so that every spacing agrees), then, when
// both are done, renderOverlay() on one. renderEarth() touches no shared state. Returns
// the samples shaded.
struct EarthScratch {
    static constexpr int kCols = 1280 / 2 + 2;  // frames up to 1280 wide use the grid
    static constexpr int kWork4 = 2420;         // kernels::kWork4
    static constexpr int kTexCols = 1280 / 4 + 2;  // the rays' places on the texture, with S = 4
    static constexpr int kDetailChunk = 16;     // the texture's per-pixel blocks set up at a time
    struct Row {
        int16_t r[kCols], g[kCols], b[kCols];
        int lo, hi;
        uint16_t tex[4 * kTexCols];  // kernels::TexRay of each ray (S = 4, the texture's detail on)
    } rows[2];
    union {
        struct {
            int32_t r[kCols], g[kCols], b[kCols];  // the current pixel row's columns
        };
        int32_t work4[kWork4];  // or a whole block row's (kernels::blockRow4)
    };
    int64_t detail[9 * kDetailChunk];  // kernels::DetailBlock x kDetailChunk
};
// scratch: 23.7 KB of working rows, one per band drawn at once (null: a shared one, so one
// call at a time). Bands drawn on several cores at once: prepareEarth() first, on one.
void prepareEarth(const Scene& s, const View& v, const Frame& f, const Style* style = nullptr);
uint32_t renderEarth(const Scene& s, const View& v, const Frame& f, int rowBegin, int rowEnd,
                     const Style* style = nullptr, EarthScratch* scratch = nullptr);
// prepareEarth(): what the bands share - the clouds' light by the Sun's height for the style's look
// (kernels::CloudLight, 16 KB, made again only when the look changes: in practice once) - made before
// they start. renderEarth() makes it itself when it finds it out of date, which is only safe when one
// band is drawn at a time; with bands on several cores, call this first (cheap when nothing changed).
void renderOverlay(const Scene& s, const View& v, const Frame& f, RenderInfo* info = nullptr,
                   const Style* style = nullptr);

// One satellite model (kModelGeneric, kModelIss, kModelTiangong), drawn at once into f with no
// Scene: centred at screen (x, y), about spanPx across, flying at headingRad (0 to the right,
// pi/2 up the screen), seen from above tilted tiltDeg, lit from the upper left (dim when !sunlit).
// For the splash's satellite. Faces are static (one call at a time).
void drawModelAt(const Frame& f, uint8_t model, float x, float y, float spanPx, float headingRad, float tiltDeg,
                 bool sunlit = true);

// --- The overlay band by band --------------------------------------------------------------
// renderOverlay() split in two: buildOverlay() works out everything it draws (stars, lines,
// markers, the satellite's model) as a list, once a frame; drawOverlay() draws the list's
// pixels in rows [rowBegin, rowEnd) only. Drawn over every row, in bands of any size and in
// any order, after the Earth's own rows, it is renderOverlay()'s picture exactly: each pixel
// gets the same blends in the same order. Each core can then draw the overlay into its band
// right after that band's Earth, while the band is still in the cache, instead of one core
// reading the whole frame back from the PSRAM afterwards; and the bands of two cores never
// touch the same pixel. buildOverlay() returns false (and drawOverlay() draws nothing) when
// the list is too short for the frame - a view pulled far back can have 3,600 lines - for the
// caller to draw that frame with renderOverlay() after the Earth instead.
struct OverlayItem {
    uint8_t kind;      // kLine, kCircle, kConvex
    uint8_t flag;      // a line's steep; a circle's ring
    uint16_t colour;   // RGB565, not swapped
    int16_t x0, y0, x1, y1;  // the pixels it may touch, inclusive (a line's exactly along it)
    union {
        struct {
            float y0, xoff, slope, hw, alpha32;
        } line;  // as LineSpan; i0, i1 from the box
        struct {
            float cx, cy, r, alpha;
            float width;
        } circle;
        int32_t poly;  // a convex fill: its index in OverlayList::poly
    };
    enum : uint8_t { kLine, kCircle, kConvex };
};
struct OverlayList {
    static constexpr int kMaxDots = 1400, kMaxItems = 4096, kMaxPolys = 48;  // polys: the ISS model 22 faces (29 Nov)
    // The list sorted into bins of binRows rows (buildOverlay's bandRows): drawOverlay() of a band
    // that is one bin (from a multiple of binRows, binRows tall or to the frame's foot) walks
    // only what touches it, in the list's order; any other band, the whole list.
    static constexpr int kMaxBins = 64, kMaxBinned = 8192;
    struct Dot {
        int16_t x, y;
        float a;  // a star's alpha (a cross of four more at 0.3 a if over 0.5)
    };
    struct Poly {
        float xs[4], ys[4];
        int n;
    };
    int dots = 0, items = 0, polys = 0;
    bool full = false;
    uint16_t dotColour = 0;
    RenderInfo info;
    Dot dot[kMaxDots];
    OverlayItem item[kMaxItems];
    Poly poly[kMaxPolys];
    int binRows = 0, bins = 0;  // 0: not binned
    uint16_t binStart[kMaxBins + 1], dotStart[kMaxBins + 1];  // into binned / binnedDots
    uint16_t binned[kMaxBinned], binnedDots[2 * kMaxDots];
};
// info: as renderOverlay()'s (the markers, the counts; its times are the list's making).
bool buildOverlay(const Scene& s, const View& v, const Frame& f, OverlayList& list, RenderInfo* info = nullptr,
                  const Style* style = nullptr, int bandRows = 48);
void drawOverlay(const OverlayList& list, const Frame& f, int rowBegin, int rowEnd);

// --- A frame buffer drawn again and again: its plain space left alone ------------------------
// Every pixel of a frame is written each frame, and on the Tab5 each 64-byte line of a panel
// page so written is first read in from the PSRAM and then written back: some 28,800 lines, the
// frame's largest cost, though most of the satellite's view (and the sky in the view from
// outside) is the same plain space colour frame after frame. PageMemory remembers, for one
// buffer, which of each row's 64-byte pieces (32 pixels from a 64-byte boundary) held only the
// space colour when it was last drawn: renderEarth() then writes only the space that wasn't
// there already, and notes what is space now; drawOverlay() and renderOverlay() note what they
// draw over; and the buffer's owner notes, with markDrawn(), whatever else it draws over the
// frame (words, buttons). The picture is the same as without it.
//
// Use: prepareMemory() once a frame, before its first renderEarth(); forget() whenever the
// buffer may have been drawn into by anything that doesn't say so (another screen, a copy into
// it), and when it is first taken up. A buffer's rows are each the business of one band (one
// core) at a time, as renderEarth()'s are, so two cores can draw into it at once.
//
// Covers: boxes the owner paints opaque over every frame (a screen's buttons), declared with
// setCovers() (below). The frame leaves a cover's pixels alone: the space and the Earth either side
// of it only (the Earth's blocks wholly under it not drawn, those cut by its edges drawn and the
// cover's pixels in them put back), the overlay's stars, circles and polygons drawn without them and
// its lines with them put back. The owner then paints a cover again only over the rows where the page
// doesn't hold it already: where the owner's own words went over it (markDrawn()), or its look
// changed. A button over plain space costs no write at all; the picture is the same.
struct PageMemory {
    static constexpr int kMaxRows = 1280, kMaxWidth = 960;  // a row's pieces in 32 bits
    static constexpr int kMaxCovers = 8, kMaxRadius = 31;
    const uint16_t* pixels = nullptr;  // the frame described (its first pixel); nullptr: nothing known
    int width = 0, height = 0, stride = 0;
    uint16_t bg = 0;                   // the space colour, in the frame's byte order
    bool ready = false;                // prepareMemory() found it the frame's
    // Per row: bit c set when piece c holds only bg - but for the pixels of the row's cover, which
    // are the owner's.
    uint32_t clean[kMaxRows] = {};
    // The covers in the frame's layout (setCovers()). Cover i takes frame rows [y0, y1) (y1 > y0; they
    // may run off the frame) and in each the columns [x0 + in, x1 - in) (clipped to the frame), in =
    // inset[d] for the row d rows from the nearer end (d < n; further in, 0): its rounded corners.
    struct CoverRows {
        int16_t x0, x1, y0, y1;
        int16_t sx, sy, sw, sh;          // as the owner gave it, on the screen
        uint8_t n;
        uint8_t inset[kMaxRadius + 1];
        uint16_t key;
    };
    int covers = 0;
    CoverRows cover[kMaxCovers];
    uint8_t coverAt[kMaxRows] = {};    // per row: 1 + the cover over it, 0 for none
    uint16_t held[kMaxRows] = {};      // per row: the key of the owner's paint its cover holds (0: none)
    void forget() { pixels = nullptr, ready = false; }
};
// Takes the memory up for this frame: kept if it describes this buffer, frame and colour
// (forget() not called since), else started afresh (nothing known to be space, no covers).
void prepareMemory(PageMemory& m, const Frame& f, const Style* style = nullptr);
// The owner drew over frame pixels [x, x + w) x [y, y + h) (clipped to the frame). Over a cover's
// rectangle: its rows there are to be painted again (coverToPaint()).
void markDrawn(PageMemory& m, const Frame& f, int x, int y, int w, int h);

// A cover: a rounded rectangle on the screen (the frame's turn applies), exactly the pixels M5GFX's
// fillRoundRect(x, y, w, h, r) fills (r <= kMaxRadius and 2 r < w, h: at 2 r = w or h its corners
// meet and overlap). The owner's paint over it must be opaque over every one of those pixels and
// touch none outside them (a label inside it: coverHolds()); key (not 0) names that paint's look -
// colours, words and all: equal keys, equal pixels. One cover a frame row: in a turned frame (a
// page) a frame row is a screen column, so a bar of buttons side by side is fine; not turned, not.
struct Cover {
    int x = 0, y = 0, w = 0, h = 0, r = 0;
    uint16_t key = 0;
};
// The frame's covers, after prepareMemory() and before the frame's first renderEarth(); they stay
// until set again, so a frame that has none any more sets n = 0. A cover that moved, went or came
// has its rows painted afresh (and the old one's pixels drawn over as the frame's). False - and no
// covers - without a memory for the frame, for more than kMaxCovers or a cover the above rules out,
// or two covers sharing a frame row: the owner then draws without (markDrawn(), painted whole).
bool setCovers(PageMemory& m, const Frame& f, const Cover* covers, int n);
// After the frame (its Earth, its overlay and the owner's markDrawn()s): the next part of cover i
// (setCovers()' order) that the owner must paint again, as a screen rectangle - for the canvas's clip:
// what the paint gives inside it is all that changes - from `next` (0 to begin; moved on); false
// when there is no more. Then coverPainted().
bool coverToPaint(const PageMemory& m, const Frame& f, int i, int& next, int& x, int& y, int& w, int& h);
// Cover i painted (its parts coverToPaint() gave): the page holds its look now.
void coverPainted(PageMemory& m, const Frame& f, int i);
// Whether screen rectangle [x, x + w) x [y, y + h) is within cover c's pixels (a label inside a button).
bool coverHolds(const Cover& c, int x, int y, int w, int h);
// The rows [top, bottom) of screen column x that cover c fills; false for a column it doesn't.
bool coverColumn(const Cover& c, int x, int& top, int& bottom);

// The footprint's angular radius (Earth central angle, radians): acos(1 / |sat|).
float footprintRadius(const Scene& s);

// The compiled-in data (Natural Earth 1:110m), for tests and tools.
int coastlineCount();
int coastlinePointCount();
// Land (1) or sea (0) under a direction, from the land mask's nearest cell.
int landAt(Vec3f dir);

}  // namespace globe
