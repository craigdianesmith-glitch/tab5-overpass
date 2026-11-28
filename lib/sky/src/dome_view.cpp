// The sky dome zoomed in and looked around (dome_view.h).
#include "dome_view.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sky {

namespace {
constexpr float kSnapToOne = 1.01f;     // a zoom this close to 1x is 1x

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

Dome viewDome(const Dome& base, const DomeView& v) {
    Dome d = base;
    const float r = base.radius * v.zoom;
    d.radius = r;
    d.cx = base.cx - v.cu * r;
    d.cy = base.cy - v.cv * r;
    return d;
}

float maxPan(float zoom) {
    if (zoom <= 1.0f) return 0.0f;
    return std::min(1.6f * (1.0f - 1.0f / zoom), 1.0f - 0.35f / zoom);
}

void clampView(DomeView& v) {
    if (!(v.zoom == v.zoom)) v.zoom = 1.0f;  // NaN
    v.zoom = clampf(v.zoom, kMinZoom, kMaxZoom);
    if (v.zoom < kSnapToOne) v.zoom = 1.0f;
    if (!(v.cu == v.cu) || !(v.cv == v.cv)) v.cu = v.cv = 0.0f;
    const float m = maxPan(v.zoom), d2 = v.cu * v.cu + v.cv * v.cv;
    if (m <= 0.0f) {
        v.cu = v.cv = 0.0f;
    } else if (d2 > m * m) {
        const float k = m / std::sqrt(d2);
        v.cu *= k;
        v.cv *= k;
    }
}

void screenToUnit(const Dome& base, const DomeView& v, float x, float y, float& u, float& w) {
    const float r = base.radius * v.zoom;
    u = v.cu + (x - base.cx) / r;
    w = v.cv + (y - base.cy) / r;
}

void unitToScreen(const Dome& base, const DomeView& v, float u, float w, float& x, float& y) {
    const float r = base.radius * v.zoom;
    x = base.cx + (u - v.cu) * r;
    y = base.cy + (w - v.cv) * r;
}

void dirToUnit(const Dome& base, Vec3f enu, float& u, float& w) {
    float x, y;
    domeProject(base, enu, x, y);
    u = (x - base.cx) / base.radius;
    w = (y - base.cy) / base.radius;
}

void pinchView(DomeView& v, const Dome& base, float scale, float x0, float y0, float x1, float y1) {
    if (!(scale > 0.0f) || !std::isfinite(scale)) return;
    if (v.follow) {
        v.zoom *= scale;
        clampView(v);
        return;
    }
    float u, w;
    screenToUnit(base, v, x0, y0, u, w);  // the sky under the fingers
    v.zoom = clampf(v.zoom * scale, kMinZoom, kMaxZoom);
    if (v.zoom < kSnapToOne) v.zoom = 1.0f;
    const float r = base.radius * v.zoom;
    v.cu = u - (x1 - base.cx) / r;
    v.cv = w - (y1 - base.cy) / r;
    clampView(v);
}

void dragView(DomeView& v, const Dome& base, float dx, float dy) {
    if (v.zoom <= 1.0f) return;
    const float r = base.radius * v.zoom;
    v.cu -= dx / r;
    v.cv -= dy / r;
    v.follow = false;
    v.glideU = v.glideV = v.glideT = 0.0f;
    clampView(v);
}

void resetView(DomeView& v) { v = DomeView(); }

void startFollow(DomeView& v, float su, float sv) {
    v.follow = true;
    v.glideU = v.cu - su;
    v.glideV = v.cv - sv;
    v.glideT = v.glideU != 0.0f || v.glideV != 0.0f ? kGlideSeconds : 0.0f;
}

bool followStep(DomeView& v, const Dome& base, float su, float sv, float dtSeconds) {
    (void)base;
    if (!v.follow) return false;
    if (dtSeconds > 0.0f) v.glideT = v.glideT > dtSeconds ? v.glideT - dtSeconds : 0.0f;
    float f = v.glideT / kGlideSeconds;
    f = f * f * f;
    v.cu = su + v.glideU * f;
    v.cv = sv + v.glideV * f;
    if (v.glideT <= 0.0f) v.glideU = v.glideV = 0.0f;
    clampView(v);
    return v.glideT > 0.0f;
}

float zoomStarBoost(float zoom) {
    if (!(zoom > 1.0f)) return 0.0f;
    if (zoom > kMaxZoom) zoom = kMaxZoom;
    return std::round(20.0f * 0.625f * std::log2(zoom)) / 20.0f;
}

StarLook zoomStarLook(float zoom) {
    StarLook l;
    const float h = std::round(10.0f * zoomStarBoost(zoom)) / 20.0f;  // half the boost, to 0.05
    if (h > 0.0f) {
        l.discMag += h;
        l.disc4Mag += h;
        l.disc3Mag += h;
    }
    return l;
}

bool isDoubleTap(uint32_t firstMs, int x0, int y0, uint32_t ms, int x, int y) {
    return firstMs != 0 && ms - firstMs <= kDoubleTapMs && std::abs(x - x0) <= kDoubleTapPx &&
           std::abs(y - y0) <= kDoubleTapPx;
}

LiveState liveState(double nowJd, double aosJd, double losJd) {
    if (nowJd < aosJd) return LiveState::Before;
    if (nowJd > losJd) return LiveState::After;
    return LiveState::During;
}

}  // namespace sky
