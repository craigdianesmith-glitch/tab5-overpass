// Country names on the globe: Overhead's place names (its src/names.cpp and include/names.h,
// Copyright 2026 Craig Smith, MIT licence; ported, with their rules and look, to the globe's
// camera). Plain C++17 with no Arduino, M5 or ESP code, as globe.h.
//
// The names and their spots come from Natural Earth 1:10m by tools/gen_countries.py (ported from
// Overhead's tools/gen_names.py): each name at the middle of the biggest name-shaped box inside its
// outline, with that box's size as the most a pixel of the name at size 1 can stand for (km per
// pixel). Each frame placeNames() works out, from the camera, how many km a screen pixel is at each
// spot - across the direction the view squeezes most, so a name towards the limb or the horizon
// shrinks with the land there - and so how big the name can be: too small to read (under size 2
// of Font0) and it is left off; the bigger first, each clear of the names before it and of the
// screen's own words and buttons. Zooming out (or a higher satellite) a small country's name
// shrinks and goes; closer, the other way. Names on the far side, crushed against the limb or
// whose box runs off the Earth or the screen are left off.
//
// Unlike Overhead's map, the globe moves under the names every frame, so each name remembers how it
// was last drawn (shown or not, its size, its letters' spread, which of its spots): it keeps them
// until the room has changed by a margin, so names don't flicker in and out or change size back
// and forth as the satellite moves.
//
// drawNames() writes the letters into a Frame (turned or not), in Font0's own 5 x 7 glyphs at a
// whole size with Overhead's spacing, light with a dark 1-pixel outline so they read over the day,
// the night and the clouds - dimmer on the night side - and tells the frame's PageMemory (if any)
// what it drew over. The font's glyphs are the caller's (M5GFX's glcdfont.h: 5 bytes a character,
// a byte a column, bit 0 the top row), so this library carries no font.
#pragma once

#include <cstdint>

#include "globe.h"

namespace globe {

// As Overhead's NameKind; the globe shows only countries yet (tools/gen_countries.py can write the
// others).
enum class NameKind : uint8_t { Country, Sea, Region, Lake, County };

// One spot of a name (lib/globe/src/countries.inc).
struct PlaceName {
    float lat, lon;   // geodetic degrees
    // The most a pixel of the name at size 1 can stand for, in km, for it to fit the room its
    // outline has around (lat, lon).
    float kmPerPx;
    uint8_t kind;
    uint8_t extra;    // one of an area's spots besides its middle
    uint16_t group;   // the area's: its spots alike
    const char* text; // capitals, its lines apart at a newline
};
int placeNameCount();
const PlaceName& placeName(int i);

// Font0 at size 1, as tools/gen_countries.py has them: a letter every 6 pixels, 8 high, and this
// between two lines.
constexpr int NAME_ADVANCE = 6, NAME_HEIGHT = 8, NAME_LINE_GAP = 3;

// A name to write, in screen pixels (the frame's turn is drawNames()'s business).
struct PlacedName {
    const char* text;
    uint16_t index;     // in placeName()
    uint8_t kind;
    uint8_t size;       // the font's
    uint8_t spacing;    // pixels between letters, besides the font's own
    int16_t x, y, w, h; // what its letters cover (the outline goes a pixel further each way)
    float day;          // 1 in daylight, 0 at night (across the terminator between)
};

// How wide a line of `letters` letters of `n` is.
int nameLineWidth(int letters, const PlacedName& n);

// Where each letter of `n` goes: draw(c, x, y) with its top left corner, at n.size - line by
// line, each centred in the name's width.
template <typename F>
void nameLetters(const PlacedName& n, F draw) {
    const char* line = n.text;
    int y = n.y;
    for (;;) {
        int letters = 0;
        while (line[letters] && line[letters] != '\n') letters++;
        int x = n.x + (n.w - nameLineWidth(letters, n)) / 2;
        for (int i = 0; i < letters; i++) {
            draw(line[i], x, y);
            x += NAME_ADVANCE * n.size + n.spacing;
        }
        if (!line[letters]) return;
        line += letters + 1;
        y += (NAME_HEIGHT + NAME_LINE_GAP) * n.size;
    }
}

// A screen rectangle the names keep off (words, buttons, markers).
struct NameRect {
    int x = 0, y = 0, w = 0, h = 0;
};

// The placer's memory and its output: a name's look from the frame before, the names to draw this
// frame. 26 KB; one per screen (its memory is of one view).
struct NamePlacer {
    static constexpr int kMaxNames = 512, kMaxPlaced = 64;
    struct State {
        uint8_t shown;   // drawn the frame before
        uint8_t size;    // at that size
        uint8_t spread;  // with this much more between its letters than its size's own
        uint8_t slot;    // at its spot (0), above it (1), below (2) or pulled in from the limb (3)
        uint8_t gone;    // frames since it was last drawn (to 255)
    };
    struct Candidate {
        uint16_t index;
        float x, y;    // its spot on the screen
        float size;    // the size it has room for, before it is made a whole one
        float key;     // the order they are tried in, the biggest first
        float day;
    };
    bool ready = false;
    Vec3f dir[kMaxNames];      // each spot's direction (geocentric, as the coastlines)
    State state[kMaxNames];
    Candidate cand[kMaxNames];
    int count = 0;             // placed this frame
    PlacedName placed[kMaxPlaced];
    uint32_t tried = 0;        // candidates tried this frame (for the log)
    // Forget how the names were drawn (a new view or satellite): the next frame places afresh.
    void forget();
};

// The names for this frame of `s` seen through `v` on a screen of width x height (the screen's,
// not a turned frame's), each kept off `reserved`, into p.placed: the bigger first. kinds: a bit
// per NameKind to show (1: countries only).
void placeNames(const Scene& s, const View& v, int width, int height, const NameRect* reserved, int nReserved,
                NamePlacer& p, uint32_t kinds = 1u << (int)NameKind::Country);

// The letters' colours, RGB888: in daylight, at night (the ink blends across the terminator), and
// their outline (opaque: a blend over what is there cost a read of every pixel for a look the eye
// can't tell from it).
struct NameLook {
    uint32_t day = 0xf4f1e8, night = 0x9aa6b2;
    uint32_t outline = 0x0b0f13;
};

// p.placed drawn into f's rows [rowBegin, rowEnd) (its turn, its byte order; clipped to it): each
// name's pixels and its 1-pixel outline, each written once; each name's box (with its outline) in
// those rows told to f.memory, if any. Drawn in bands, in any order and on several cores at once
// (bands that share no row), it is the picture drawn whole: so GlobeScreen draws each band's names
// right after its overlay, while the band is in the cache. font: 5 bytes a character (glcdfont.h's
// `font`), a byte a column, bit 0 the top row. Returns the pixels written.
uint32_t drawNames(const NamePlacer& p, const Frame& f, const uint8_t* font, int rowBegin = 0, int rowEnd = 1 << 30,
                   const NameLook* look = nullptr);

}  // namespace globe
