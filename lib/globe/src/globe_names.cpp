// Country names on the globe (globe_names.h): Overhead's src/names.cpp (MIT), its placer's rules
// and constants, ported from its radar's flat plot to the globe's camera.
#include "globe_names.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace globe {
namespace {

// tools/gen_countries.py's table: about three hundred names, in order of latitude.
#include "countries.inc"
constexpr int kNameCount = (int)(sizeof(kPlaceNames) / sizeof(kPlaceNames[0]));
static_assert(kNameCount <= NamePlacer::kMaxNames, "NamePlacer holds every name");

// --- Overhead's rules (its src/names.cpp, as they were) ----------------------------------------
// A name takes this much of the room it has, so that it sits inside its outline with some of the
// outline around it.
constexpr float FILL = 0.8f;
constexpr float FILL_OF[] = {FILL, FILL, FILL, FILL, 0.6f};
// Smaller than this it can't be read, and is left off.
constexpr int MIN_SIZE = 2;
// Its kind's: the most the font is scaled up; the space between letters, over the font's own
// pixel, at size 1; and the most it spreads to, as a name grows towards the next size.
constexpr uint8_t MAX_SIZE[] = {3, 3, 2, 2, 2};
constexpr uint8_t SPACING[] = {2, 2, 1, 1, 1};  // as tools/gen_countries.py has them
constexpr uint8_t MAX_SPREAD[] = {2, 2, 1, 1, 1};
// Between one name and the next, and from the edge (here: the screen's and the Earth's).
constexpr int NAME_PAD = 8, EDGE_PAD = 4;
// Where its spot is taken, a name is tried this far above it and below, if its room reaches that far.
constexpr int NUDGE_PAD = 6;
// A name pulled in from across the Earth's outline - see placeNames() - is tried this many times past
// where it first fits inside it.
constexpr int PULL_STEPS = 4;

// --- The globe's own ----------------------------------------------------------------------------
// A name comes in, at MIN_SIZE, once its whole box (FILL 1) is this many of its pixels at size 1:
// up to a third past its box at MIN_SIZE until it has the room for it. Overhead's rule (FILL of
// the box at MIN_SIZE) left the globe nearly bare: it never comes closer than the satellite, and
// from the ISS at 420 km (1.9 km a pixel under it) only Germany and France had that room in
// Europe - over Glasgow not even Scotland or Ireland, with 1.6 to 1.8 - where Overhead, closer
// in, names the regions instead. There are no borders on the globe for a name to
// run over. From there up, the size is Overhead's: FILL of the room, whole, MIN_SIZE to MAX_SIZE.
constexpr float kMinRoom = 1.5f;
// From what the screen's words, buttons and markers take, besides their own rectangles.
constexpr int RESERVED_PAD = 6;
// Not crushed against the limb: the ground at the spot faces the eye within acos(0.30) = 73
// degrees to be named, and stays named to acos(0.22) = 77 (the size rule below shrinks a name
// there anyway; this keeps the last slivers of the limb clear).
constexpr float kShowCos = 0.30f, kKeepCos = 0.22f;
// Hysteresis, so that a name moving with the ground doesn't flicker: one drawn the frame before
// stays until its room is under this share of what it came in with (kMinRoom); keeps its size until
// the room is this far past either end of that size's band; and its letters' spread until that is
// this many pixels past either end of its own (the spread moves nine times as fast as the room for
// a name of six letters). Names drawn the frame before are tried before any that weren't, so a
// newcomer never pushes one off; and a name gone - pushed off by another, or out of room - stays
// gone this many frames before it may come back.
constexpr float kKeepShare = 0.88f, kSizeMargin = 0.25f, kSpreadMargin = 1.0f;
constexpr int kMinGoneFrames = 24;
// A name not drawn the frame before comes in only this far from the screen's sides (EDGE_PAD once
// in): one coming in at the side the ground is leaving by was gone again the next frame.
constexpr int NEW_EDGE_PAD = 32;
// The ground's scale at a spot, from the screen positions of points this far east and north of it.
constexpr float kScaleStepKm = 20.0f;
// The terminator's half width for the letters' day and night colours (Style::terminatorDeg's).
constexpr float kTerminatorSin = 0.1045f;  // sin 6 degrees

int lettersOf(const char* line) {
    int n = 0;
    while (line[n] && line[n] != '\n') n++;
    return n;
}

// The geocentric direction of a geodetic latitude and longitude on the WGS-84 ellipsoid, as
// tools/gen_coastlines.py turns the coastlines' points: so a name sits where the coast drawn is.
Vec3f geodeticDir(float latDeg, float lonDeg) {
    constexpr float k = 0.99330562f;  // (1 - f)^2
    const float lat = std::atan(k * std::tan(latDeg * kDeg));
    const float lo = lonDeg * kDeg;
    return {std::cos(lat) * std::cos(lo), std::cos(lat) * std::sin(lo), std::sin(lat)};
}

bool overlaps(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh, int pad) {
    return ax - pad < bx + bw && ax + aw + pad > bx && ay - pad < by + bh && ay + ah + pad > by;
}

// The screen pixels a km of ground at `surface` takes on the smaller of its two axes - a km east
// and a km north, the axes of the name's box in tools/gen_countries.py - so that the view's squeeze
// towards the limb and the horizon shrinks the name with the land. 0 if it can't be worked out.
// (The smaller singular value - the squeeze in the worst direction, east and north sheared
// together - left out Ireland and France from the ISS over Glasgow, both plainly room for a name
// on the screen.)
float pxPerKm(const Camera& cam, Vec3f surface, float sx, float sy) {
    Vec3f east = cross(Vec3f{0, 0, 1}, surface);
    if (dot(east, east) < 1e-8f) east = Vec3f{0, 1, 0};
    east = normalize(east);
    const Vec3f north = cross(surface, east);
    const float h = kScaleStepKm / kEarthRadiusKm;
    float ex, ey, nx, ny;
    if (!project(cam, surface + east * h, ex, ey) || !project(cam, surface + north * h, nx, ny)) return 0;
    const float e2 = (ex - sx) * (ex - sx) + (ey - sy) * (ey - sy);
    const float n2 = (nx - sx) * (nx - sx) + (ny - sy) * (ny - sy);
    return std::sqrt(std::min(e2, n2)) * (1.0f / kScaleStepKm);
}

// Whether `p` can go where it is: on the screen (`edge` in from its sides) and whole on the Earth (its corners EDGE_PAD out
// on it: the Earth's outline is a circle, so the box between them is too), clear of the reserved
// rectangles and of the names already placed.
bool fits(const Camera& cam, int width, int height, int edge, const PlacedName& p, const NameRect* reserved, int nReserved,
          const PlacedName* placed, int count) {
    if (p.x < edge || p.y < edge || p.x + p.w > width - edge || p.y + p.h > height - edge) return false;
    for (int i = 0; i < nReserved; ++i) {
        const NameRect& r = reserved[i];
        if (overlaps(p.x, p.y, p.w, p.h, r.x, r.y, r.w, r.h, RESERVED_PAD)) return false;
    }
    for (int i = 0; i < count; ++i) {
        const PlacedName& o = placed[i];
        if (overlaps(p.x, p.y, p.w, p.h, o.x, o.y, o.w, o.h, NAME_PAD)) return false;
    }
    for (int k = 0; k < 4; ++k) {
        const float x = (k & 1) ? p.x + p.w + EDGE_PAD : p.x - EDGE_PAD;
        const float y = (k & 2) ? p.y + p.h + EDGE_PAD : p.y - EDGE_PAD;
        Vec3f g;
        if (!screenToGlobe(cam, x, y, g)) return false;
    }
    return true;
}

// How far a name `w` by `h` with its middle at (x, y) from the circle's must go straight in towards
// it to be whole inside a circle of `inner`: the least that takes each of its corners in. Negative
// where none does - it is wider than the circle there. (Overhead's pullInside(), as it was.)
float pullInside(float x, float y, float w, float h, float inner) {
    float away = std::hypot(x, y), most = 0;
    if (away <= 0) return -1;
    float ux = -x / away, uy = -y / away;
    for (int k = 0; k < 4; k++) {
        // The corner moved s along u is inside where s^2 + 2s(q.u) + |q|^2 - inner^2 <= 0: from the
        // lesser root to the greater.
        float qx = x + (k & 1 ? w : -w) / 2, qy = y + (k & 2 ? h : -h) / 2;
        float along = qx * ux + qy * uy, rest = along * along - (qx * qx + qy * qy) + inner * inner;
        if (rest < 0) return -1;
        most = std::max(most, -along - std::sqrt(rest));
    }
    return most;
}

// The Earth's outline on the screen, a circle (the stereographic lens keeps it one wherever the
// view is turned; globe.cpp's sphereOutline() for the sphere itself). False when it goes round
// behind the eye.
bool earthOutline(const Camera& cam, float& cx, float& cy, float& r) {
    const float dist = length(cam.eye);
    if (!(dist > 1)) return false;
    const Vec3f toCentre = cam.eye * (-1.0f / dist);
    const float X = dot(toCentre, cam.right), Y = dot(toCentre, cam.up), Z = dot(toCentre, cam.fwd);
    const float l = std::sqrt(X * X + Y * Y);
    const float gamma = std::atan2(l, Z), alpha = std::asin(std::min(1.0f, 1.0f / dist));
    if (gamma + alpha > kPi - 0.02f) return false;
    const float r1 = 2 * cam.focal * std::tan(0.5f * (gamma - alpha)), r2 = 2 * cam.focal * std::tan(0.5f * (gamma + alpha));
    const float ux = l > 1e-9f ? X / l : 1.0f, uy = l > 1e-9f ? Y / l : 0.0f;
    const float m = 0.5f * (r1 + r2);
    cx = cam.cx + m * ux, cy = cam.cy - m * uy, r = 0.5f * (r2 - r1);
    return true;
}

}  // namespace

int placeNameCount() { return kNameCount; }
const PlaceName& placeName(int i) { return kPlaceNames[i]; }

int nameLineWidth(int letters, const PlacedName& n) {
    // The last letter's own blank column is no part of it.
    return letters ? letters * (NAME_ADVANCE * n.size + n.spacing) - n.spacing - n.size : 0;
}

void NamePlacer::forget() {
    for (State& st : state) st = {0, 0, 0, 0, 255};  // none drawn, none waiting to come back
    count = 0;
}

void placeNames(const Scene& s, const View& v, int width, int height, const NameRect* reserved, int nReserved,
                NamePlacer& p, uint32_t kinds) {
    if (!p.ready) {
        for (int i = 0; i < kNameCount; ++i) p.dir[i] = geodeticDir(kPlaceNames[i].lat, kPlaceNames[i].lon);
        p.forget();
        p.ready = true;
    }
    p.count = 0;
    p.tried = 0;
    const Camera cam = makeCamera(s, v, width, height);
    const Vec3f eye = cam.eye;
    const float margin = 0.5f * (float)std::max(width, height);  // a spot this far off the screen: no name of it is on it
    float ocx = 0, ocy = 0, orad = -1;
    const bool outline = earthOutline(cam, ocx, ocy, orad);

    // The names with room enough on the screen, at their spots.
    int n = 0;
    for (int i = 0; i < kNameCount; ++i) {
        const PlaceName& pn = kPlaceNames[i];
        NamePlacer::State& st = p.state[i];
        const bool was = st.shown != 0;
        st.shown = 0;
        if (!was && st.gone < 255) st.gone++;
        if (!(kinds >> pn.kind & 1)) continue;
        if (!was && st.gone < kMinGoneFrames) continue;
        const Vec3f P = p.dir[i];
        const Vec3f toEye = eye - P;
        const float along = dot(P, toEye);
        if (along <= 0) continue;  // the far side
        const float cosv = along / length(toEye);
        if (cosv < (was ? kKeepCos : kShowCos)) continue;
        float sx, sy;
        if (!project(cam, P, sx, sy)) continue;
        if (sx < -margin || sy < -margin || sx > width + margin || sy > height + margin) continue;
        const float size = FILL_OF[pn.kind] * pn.kmPerPx * pxPerKm(cam, P, sx, sy);
        const float least = FILL_OF[pn.kind] * kMinRoom;
        if (size < (was ? kKeepShare * least : least)) continue;
        const float d = dot(P, s.sun);
        const float day = std::min(1.0f, std::max(0.0f, (d + kTerminatorSin) / (2 * kTerminatorSin)));
        st.shown = was ? 1 : 0;  // for now: what it was, for the order below
        p.cand[n++] = {(uint16_t)i, sx, sy, size, size + (was ? 1000.0f : 0.0f), day};
    }

    // One spot an area: its middle if that is here, or else the nearest of its others to the
    // screen's middle (countries have none but their middle).
    NamePlacer::Candidate* c0 = p.cand;
    const float mx = 0.5f * width, my = 0.5f * height;
    auto away = [&](const NamePlacer::Candidate& c) { return (c.x - mx) * (c.x - mx) + (c.y - my) * (c.y - my); };
    std::sort(c0, c0 + n, [&](const NamePlacer::Candidate& a, const NamePlacer::Candidate& b) {
        const PlaceName &na = kPlaceNames[a.index], &nb = kPlaceNames[b.index];
        if (na.group != nb.group) return na.group < nb.group;
        if (na.extra != nb.extra) return na.extra < nb.extra;
        return away(a) < away(b);
    });
    n = (int)(std::unique(c0, c0 + n,
                          [&](const NamePlacer::Candidate& a, const NamePlacer::Candidate& b) {
                              return kPlaceNames[a.index].group == kPlaceNames[b.index].group;
                          }) -
              c0);
    // The kinds in their order, and of each those shown the frame before first, then the biggest first.
    std::sort(c0, c0 + n, [&](const NamePlacer::Candidate& a, const NamePlacer::Candidate& b) {
        const int ka = kPlaceNames[a.index].kind, kb = kPlaceNames[b.index].kind;
        if (ka != kb) return ka < kb;
        if (a.key != b.key) return a.key > b.key;
        return a.index < b.index;
    });

    for (int ci = 0; ci < n && p.count < NamePlacer::kMaxPlaced; ++ci) {
        const NamePlacer::Candidate& c = c0[ci];
        const PlaceName& pn = kPlaceNames[c.index];
        NamePlacer::State& st = p.state[c.index];
        const bool was = st.shown != 0;
        st.shown = 0;
        p.tried++;
        const int kind = pn.kind;
        PlacedName q = {pn.text, c.index, (uint8_t)kind, 0, 0, 0, 0, 0, 0, c.day};
        // Its size: the whole one its room takes, kept from the frame before while the room is near it.
        int size = std::max(MIN_SIZE, std::min((int)c.size, (int)MAX_SIZE[kind]));
        if (was && st.size >= MIN_SIZE && st.size <= MAX_SIZE[kind] && c.size >= st.size - kSizeMargin &&
            (st.size == MAX_SIZE[kind] || c.size < st.size + 1 + kSizeMargin))
            size = st.size;
        q.size = (uint8_t)size;
        // Its lines, and the longest of them in letters.
        int lines = 0, longest = 0;
        for (const char* line = q.text;; line += lettersOf(line) + 1) {
            lines++;
            longest = std::max(longest, lettersOf(line));
            if (!line[lettersOf(line)]) break;
        }
        // As wide as the room it has at its size, spread apart up to the most.
        PlacedName unit = q;
        unit.size = 1;
        unit.spacing = SPACING[kind];
        const int unitW = nameLineWidth(longest, unit);
        int spread = 0;
        if (longest > 1) {
            const float most = (float)MAX_SPREAD[kind] * size;
            const float spare = std::min(most, std::max(0.0f, (c.size - size) * unitW / (longest - 1)));
            spread = (int)spare;
            if (was && st.size == size && st.spread <= most && spare >= st.spread - kSpreadMargin &&
                spare < st.spread + 1 + kSpreadMargin)
                spread = st.spread;
        }
        q.spacing = (uint8_t)(SPACING[kind] * size + spread);
        q.w = (int16_t)nameLineWidth(longest, q);
        q.h = (int16_t)(lines * NAME_HEIGHT * size + (lines - 1) * NAME_LINE_GAP * size);
        q.x = (int16_t)std::lround(c.x - q.w / 2.0f);
        const int unitH = lines * NAME_HEIGHT + (lines - 1) * NAME_LINE_GAP;
        const float slack = (c.size / FILL_OF[kind] * unitH - q.h) / 2.0f;  // its room above and below it
        const float nudge = q.h + NUDGE_PAD;
        const int tries = slack >= nudge ? 3 : 1;
        // A name drawn the frame before keeps the place it had - its spot, above it, below it or
        // pulled in from the limb - or goes: it never hops from one to another. A newcomer tries
        // them in turn.
        const int kept = was ? st.slot : -1;
        for (int slot = 0; slot < tries; ++slot) {
            if (kept >= 0 && slot != kept) continue;
            q.y = (int16_t)std::lround(c.y - q.h / 2.0f + (slot == 0 ? 0 : slot == 1 ? -nudge : nudge));
            if (fits(cam, width, height, was ? EDGE_PAD : NEW_EDGE_PAD, q, reserved, nReserved, p.placed, p.count)) {
                p.placed[p.count++] = q;
                st = {1, (uint8_t)size, (uint8_t)spread, (uint8_t)slot, 0};
                break;
            }
        }
        // Across the Earth's outline at its spot, its room going on past it - a big country near
        // the limb: pulled straight in towards the outline's middle until it is whole inside it,
        // and if something is in the way there, further, so long as it is no further than its room
        // reaches past it across - tried there and at three between (Overhead's pull into its ring).
        if (st.shown || !outline || (kept >= 0 && kept != 3)) continue;
        const float x = c.x - ocx, y = c.y - ocy, away = std::hypot(x, y);
        const float least = pullInside(x, y, q.w, q.h, orad - 2 * EDGE_PAD);
        const float most = (c.size / FILL_OF[kind] * unitW - q.w) / 2.0f;
        for (int k = 0; least > 0 && least <= most && k <= PULL_STEPS; k++) {
            const float pull = least + (most - least) * k / PULL_STEPS;
            q.x = (int16_t)std::lround(c.x - pull * x / away - q.w / 2.0f);
            q.y = (int16_t)std::lround(c.y - pull * y / away - q.h / 2.0f);
            if (fits(cam, width, height, was ? EDGE_PAD : NEW_EDGE_PAD, q, reserved, nReserved, p.placed, p.count)) {
                p.placed[p.count++] = q;
                st = {1, (uint8_t)size, (uint8_t)spread, 3, 0};
                break;
            }
        }
    }
}

// --- Drawing ------------------------------------------------------------------------------------
namespace {

inline uint16_t rgb565(uint32_t c) {
    return (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f));
}
inline uint32_t mix(uint32_t a, uint32_t b, float t) {  // a to b, RGB888
    auto ch = [&](int s) {
        const float x = (float)((a >> s) & 0xff), y = (float)((b >> s) & 0xff);
        return (uint32_t)std::lround(x + (y - x) * t) << s;
    };
    return ch(16) | ch(8) | ch(0);
}
inline uint16_t swap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

// A glyph column's 8 bits each made `s` bits (s 1 to 3): bit b to bits [b s, b s + s). Made by the
// compiler, so the two cores drawing bands at once share nothing that is written.
struct Expand {
    uint32_t t[4][256];
    constexpr Expand() : t() {
        for (int s = 1; s <= 3; ++s)
            for (int v = 0; v < 256; ++v) {
                uint32_t o = 0;
                for (int b = 0; b < 8; ++b)
                    if (v >> b & 1) o |= ((1u << s) - 1) << (b * s);
                t[s][v] = o;
            }
    }
};
constexpr Expand kExpand;
static_assert(MAX_SIZE[0] <= 3 && MAX_SIZE[1] <= 3 && MAX_SIZE[2] <= 3, "kExpand goes to size 3");
// A name with its outline is at most 64 pixels tall (two lines at size 3: 59): a column of it is a
// uint64_t, bit 0 the outline's row above the letters.
static_assert((2 * NAME_HEIGHT + NAME_LINE_GAP) * 3 + 2 <= 64, "two lines at size 3 in 64 bits");

// r / s for the columns of a letter (r < 5 s, s 1 to 3): the glyph's column.
struct Div {
    uint8_t t[4][16];
    constexpr Div() : t() {
        for (int s = 1; s <= 3; ++s)
            for (int r = 0; r < 16; ++r) t[s][r] = (uint8_t)(r / s);
    }
};
constexpr Div kDiv;

// The letters' pixels of `n` a screen column at a time, left to right, as bits from its box's top
// less one (n.y - 1): each line of it where its letters are (nameLetters()' layout), stepped along
// without a division a column.
struct Columns {
    static constexpr int kMaxLines = 4;
    struct Line {
        const char* text;
        int letters, top;
        int d;     // the column's distance from the line's left (negative: not yet in it)
        int k, r;  // with d >= 0: its letter, and its column within the letter's advance
    } line[kMaxLines];
    int lines = 0, s = 1, adv = 1;
    const uint8_t* font;

    Columns(const PlacedName& n, const uint8_t* f, int x) : font(f) {
        s = n.size, adv = NAME_ADVANCE * s + n.spacing;
        int top = 1;
        for (const char* t = n.text; lines < kMaxLines;) {
            const int letters = lettersOf(t);
            Line& l = line[lines++];
            l.text = t, l.letters = letters, l.top = top;
            l.d = x - (n.x + (n.w - nameLineWidth(letters, n)) / 2);
            l.k = l.d >= 0 ? l.d / adv : 0;
            l.r = l.d >= 0 ? l.d - l.k * adv : 0;
            if (!t[letters]) break;
            t += letters + 1;
            top += (NAME_HEIGHT + NAME_LINE_GAP) * s;
        }
    }
    // This column's bits, and on to the next.
    uint64_t next() {
        uint64_t m = 0;
        for (int i = 0; i < lines; ++i) {
            Line& l = line[i];
            if (l.d < 0) {
                if (++l.d == 0) l.k = 0, l.r = 0;
                continue;
            }
            if (l.k < l.letters && l.r < 5 * s)
                m |= (uint64_t)kExpand.t[s][font[(uint8_t)l.text[l.k] * 5 + kDiv.t[s][l.r]]] << l.top;
            if (++l.r == adv) l.r = 0, l.k++;
        }
        return m;
    }
};

}  // namespace

uint32_t drawNames(const NamePlacer& p, const Frame& f, const uint8_t* font, int rowBegin, int rowEnd,
                   const NameLook* look) {
    static const NameLook kLook;
    const NameLook& lk = look ? *look : kLook;
    if (!font || !f.pixels || p.count == 0) return 0;
    const bool turned = f.turn == 1 || f.turn == 3;
    const int sw = turned ? f.height : f.width, sh = turned ? f.width : f.height;  // the screen's
    const int stride = f.stride > 0 ? f.stride : f.width;
    const int r0 = std::max(rowBegin, 0), r1 = std::min(rowEnd, f.height);  // the frame's rows drawn
    if (r0 >= r1) return 0;
    // Screen (x, y) at frame offset o0 + x dx + y dy (globe.h's Frame::turn).
    long o0 = 0, dx = 1, dy = stride;
    if (f.turn == 1) o0 = (long)(sw - 1) * stride, dx = -stride, dy = 1;  // frame (y, Ws - 1 - x)
    else if (f.turn == 3) o0 = sh - 1, dx = stride, dy = -1;              // frame (Hs - 1 - y, x)
    const uint16_t outline565 = rgb565(lk.outline), outlineV = f.swapBytes ? swap16(outline565) : outline565;
    uint32_t written = 0;
    for (int ni = 0; ni < p.count; ++ni) {
        const PlacedName& n = p.placed[ni];
        const int bx = n.x - 1, by = n.y - 1, bw = n.w + 2, bh = n.h + 2;  // with the outline
        if (bh > 64 || bw <= 2) continue;
        auto bits = [](int lo, int hi) -> uint64_t {  // bits [lo, hi) of a column
            lo = std::max(lo, 0), hi = std::min(hi, 64);
            if (lo >= hi) return 0;
            const uint64_t upTo = hi == 64 ? ~(uint64_t)0 : ((uint64_t)1 << hi) - 1;
            return upTo & ~(((uint64_t)1 << lo) - 1);
        };
        // The screen columns in the band's frame rows, and the screen rows (as bits) in them: a turned
        // frame's row is a screen column; an unturned one's, a screen row.
        int xa = std::max(bx, 0), xb = std::min(bx + bw, sw);
        uint64_t window = bits(std::max(0, -by), std::min(bh, sh - by));
        if (f.turn == 1) xa = std::max(xa, sw - r1), xb = std::min(xb, sw - r0);
        else if (f.turn == 3) xa = std::max(xa, r0), xb = std::min(xb, r1);
        else window &= bits(r0 - by, r1 - by);
        if (xa >= xb || !window) continue;
        const uint16_t ink565 = rgb565(mix(lk.night, lk.day, n.day)), inkV = f.swapBytes ? swap16(ink565) : ink565;
        // Column by column, the outline from the letters' columns either side: their pixels grown by
        // one each way (8 neighbours), less their own.
        Columns cols(n, font, xa - 1);
        uint64_t prev = cols.next(), cur = cols.next();
        for (int x = xa; x < xb; ++x) {
            const uint64_t next = cols.next();
            const uint64_t near = prev | cur | next;
            const uint64_t any = (near | near << 1 | near >> 1) & window;
            uint16_t* col = f.pixels + o0 + (long)x * dx + (long)by * dy;
            // Down the column a bit at a time (the P4 has no count-trailing-zeros instruction: a
            // library call a pixel cost more than the shifts).
            for (int half = 0; half < 2; ++half) {
                uint32_t w = (uint32_t)(any >> (32 * half)), own = (uint32_t)(cur >> (32 * half));
                for (uint16_t* q = col + 32 * half * dy; w; w >>= 1, own >>= 1, q += dy)
                    if (w & 1) {
                        *q = own & 1 ? inkV : outlineV;
                        written++;
                    }
            }
            prev = cur, cur = next;
        }
        if (f.memory) {
            // The box as the frame's (turn 1: frame (Y, Ws - 1 - X); 3: (Hs - 1 - Y, X)), its rows in the band.
            int fx = bx, fy = by, fw = bw, fh = bh;
            if (f.turn == 1) fx = by, fy = sw - bx - bw, fw = bh, fh = bw;
            else if (f.turn == 3) fx = sh - by - bh, fy = bx, fw = bh, fh = bw;
            const int ya = std::max(fy, r0), yb = std::min(fy + fh, r1);
            if (ya < yb) markDrawn(*f.memory, f, fx, ya, fw, yb - ya);
        }
    }
    return written;
}

}  // namespace globe
