// The sky dome zoomed in and looked around (DESIGN.md 7.2, "Zoom"): the sums behind
// SkyDomeScreen's pinch, drag, double tap and follow, and its Live button's state, free of
// M5 and Arduino so test/test_sky checks them on the host.
//
// The zoomed dome is the whole-sky chart magnified: the same azimuthal equidistant projection
// (north up, east on the left, the horizon a circle), its radius `zoom` times the base dome's
// and its zenith moved so that the part of the sky being looked at sits at the view's centre,
// which is the base dome's centre (the middle of the dome's square). So everything the dome
// draws - the kernels' stars, lines and rings, the planets, the Moon, the pass track, the labels
// - follows the zoom by projecting with viewDome() in place of the base dome: nothing in the
// projection or its assembly changes.
#pragma once

#include <cstdint>

#include "sky.h"
#include "sky_kernels.h"

namespace sky {

// The view: how far in, and the sky at the view's centre as a point of the whole-sky dome, in
// units of its horizon's radius from the zenith (u to the right on the screen, v down: the base
// dome's own axes; |(u, v)| = 1 is the horizon). 1x, centred, following is the dome as it always
// was.
struct DomeView {
    float zoom = 1.0f;
    float cu = 0.0f, cv = 0.0f;
    bool follow = true;            // the satellite kept at the centre while the pass plays
    float glideU = 0, glideV = 0;  // a glide to the satellite: how far off the centre began
    float glideT = 0;              // and the seconds of it left (0: none)
};

constexpr float kMinZoom = 1.0f, kMaxZoom = 4.0f;

// The dome to project with: the base magnified `zoom` times, the view's centre at the base's.
Dome viewDome(const Dome& base, const DomeView& v);

// How far from the zenith the view's centre may be, in horizon radii: min(1.6 (1 - 1/zoom),
// 1 - 0.35 / zoom). Nowhere at 1x (a drag does nothing there); zoomed in, out until the horizon
// is 0.35 of the 1x radius (104 px on the Tab5) from the view's centre - so a satellite low in
// the sky is still followed at the centre or close to it, the horizon and its compass letter
// come into view, and at least two thirds of the view is still sky.
float maxPan(float zoom);
// The zoom into [1, 4] (within 1% of 1x is 1x), the centre within maxPan of the zenith.
void clampView(DomeView& v);

// A screen point of the view as the base dome's unit coordinates, and back.
void screenToUnit(const Dome& base, const DomeView& v, float x, float y, float& u, float& w);
void unitToScreen(const Dome& base, const DomeView& v, float u, float w, float& x, float& y);
// A horizon-frame direction as unit coordinates (on the base dome; outside 1 below the horizon).
void dirToUnit(const Dome& base, Vec3f enu, float& u, float& w);

// A pinch: the fingers' spacing grew by `scale` (now / before) while their midpoint moved from
// (x0, y0) to (x1, y1). Following: the zoom alone, about the view's centre (the satellite stays
// put). Otherwise the sky under the fingers stays under them: zoomed about the midpoint, and
// moved with it.
void pinchView(DomeView& v, const Dome& base, float scale, float x0, float y0, float x1, float y1);
// One finger dragged (dx, dy) pixels: the sky moves with it and following stops. At 1x nothing.
void dragView(DomeView& v, const Dome& base, float dx, float dy);
// A double tap: the whole sky again, 1x, centred, following.
void resetView(DomeView& v);
// The Follow button: following again, gliding from where the view is to the satellite at (su, sv).
void startFollow(DomeView& v, float su, float sv);
// Following, once a frame: the centre on the satellite at (su, sv), plus what is left of the
// glide - its first offset times (time left / 0.4 s)^3, an ease-out that arrives in 0.4 s
// whatever the distance or the frame rate - so the satellite is then exactly at the centre,
// frame after frame, with no lag however fast the pass plays. True while still gliding.
constexpr float kGlideSeconds = 0.4f;
bool followStep(DomeView& v, const Dome& base, float su, float sv, float dtSeconds);

// Zoomed in, the stars go deeper: 0.625 magnitudes more for each doubling (1.25 at 4x), in the
// catalogue's 0.05-magnitude steps; and the stars' stamps (StarLook) move with half of that, so
// a star that was a faint pixel at 1x is a cross at 4x and the brighter discs grow a step - the
// field reads like a deeper chart, not the same dots spread apart. 1x: 0 and the 1x look.
float zoomStarBoost(float zoom);
StarLook zoomStarLook(float zoom);

// Taps: a second within 400 ms and 60 pixels of the first is a double tap.
constexpr uint32_t kDoubleTapMs = 400;
constexpr int kDoubleTapPx = 60;
bool isDoubleTap(uint32_t firstMs, int x0, int y0, uint32_t ms, int x, int y);

// The Live button: before the pass rises it is greyed ("Live at HH:MM", its rise), during it an
// ordinary button, after it sets greyed again ("Pass over"). At AOS and at LOS exactly: During.
enum class LiveState : uint8_t { Before, During, After };
LiveState liveState(double nowJd, double aosJd, double losJd);

}  // namespace sky
