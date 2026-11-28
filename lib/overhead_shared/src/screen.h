// Copied from overhead (github.com/craigdianesmith-glitch/overhead-desktop, desktop @ 0af7c1b) include/screen.h; changes: page mode (the panel's framebuffer pages flipped at vsync, Overpass 27 Nov 2026: pagesBegin(), pageCanvas() and the rest, at the end; pageWrites() 28 Nov); the overlay kept out of the canvas but for its pushes, and paintOverlay() (Overpass's alert banner, 28 Nov).
#pragma once

#include <M5Unified.h>

// One shared landscape (1280x720) off-screen canvas that every screen draws
// into, pushed to the panel by the ESP32-P4's PPA (its 2D graphics
// accelerator) rather than by the CPU.
//
// Why: the Tab5's panel framebuffer is physically portrait (720x1280), so in
// the landscape orientation this app runs at, every horizontal line of the UI
// is a *column* in memory. LovyanGFX's rotated pushSprite therefore can't
// memcpy - it walks the image pixel by pixel. Measured on this device, a
// full-screen push costs 650ms that way; the PPA does the same rotation in
// 42ms, a single table row in under 4ms, and one table cell in 0.6ms.
//
// So: draw unrotated (cheap - straight memcpy inside the canvas), mark what
// changed, and let the hardware rotate just those regions onto the panel.
namespace screen {

// Call once after M5.begin(). Returns false only if the canvas can't be
// allocated; a missing PPA falls back to LovyanGFX's own push.
bool init();

// The canvas every screen draws into. Always landscape, whatever the rotation.
M5Canvas &canvas();

// 3 = normal, 1 = device flipped end-for-end. Mirrors main.cpp's g_rotation.
void setRotation(int lgfxRotation);

// Hardware fill of the whole canvas (~5ms, vs ~42ms for canvas().fillScreen()).
void clear(uint16_t color);

// How many times clear() has filled the whole canvas: what was drawn before
// the count last changed is no longer in it. For the WiFi screen, to tell
// whether the passphrase it drew can still be there once it has been left.
uint32_t clears();

// Hardware fill of part of it, marked dirty. Worth it for a large area: the
// radar's plot square fills in a fraction of the 15ms canvas().fillRect()
// takes, the CPU being slow to write that much into PSRAM.
void fillRect(int x, int y, int w, int h, uint16_t color);

void markDirty(int x, int y, int w, int h);
void markAllDirty();

// A part of the canvas that a screen keeps from one frame to the next and
// draws again only when what it shows changes - the follow telemetry - and
// that has to be drawn again too once anything else has been drawn over it:
// a full redraw, a card. watch() starts watching (x, y, w, h), once it has
// been drawn; touched() says whether anything has been marked dirty over it
// since, or pushed by pushRects(), which every canvas write is.
void watch(int x, int y, int w, int h);
bool touched();

// Push everything marked dirty to the panel, then start a fresh dirty list.
void flush();
// Until the next flush(), regions marked are kept as they are - absorbed only
// by one they lie inside, and cut back where one already marked takes in all
// of their height - rather than run together, and that flush sends each on
// its own: for a plot drawn whole under a card or a list, whose column,
// footer and readout in the left margin, run together, are the whole screen.
void keepApart();

// Something drawn over whichever screen is up - the alert banner. `draw`
// paints it into the canvas and returns true, or returns false when it isn't
// to be shown on the screen that is up. It is repainted at any flush whose
// dirty regions touch (x, y, w, h), so a screen redrawing underneath can't
// wipe it; to show it the first time, mark that region dirty and flush.
// (Overpass, 28 Nov 2026:) it is painted into the canvas only for the push:
// the screen's pixels under it are kept and put back once the flush is done,
// so the canvas holds the screen alone. Taking it down is setOverlay(nullptr,
// ...) and its region marked dirty and flushed - nothing to redraw.
using OverlayFn = bool (*)(M5Canvas &canvas);
void setOverlay(OverlayFn draw, int x, int y, int w, int h);
// For a screen that draws its frames past the canvas (the globe, into the
// panel's pages): the overlay, if one is set, painted into `target` (screen
// coordinates), its font and text style left as they were; true if it drew,
// with the rect it was given.
bool paintOverlay(M5Canvas &target, int &x, int &y, int &w, int &h);

// The whole canvas, converted by the PPA to YUV 4:2:0 in the packed layout
// the P4's H.264 encoder takes (odd lines U Y Y, even lines V Y Y), for
// encoding as a video frame. BT.601, limited range - what a decoder assumes
// of a stream that doesn't say. `out` must be 64-byte aligned and hold
// 1280 * 720 * 3 / 2 bytes. False if the PPA isn't available or refused.
constexpr size_t YUV420_BYTES = 1280 * 720 * 3 / 2;
bool toYuv420(uint8_t *out, size_t outBytes);

// For an encoder that keeps its last frame and converts only what has changed
// since: every region marked dirty since the last call, whether or not it has
// been flushed. The list collapses to a bounding box when it overflows, so it
// may say more than changed, never less.
struct Region {
    int16_t x, y, w, h;
};
constexpr int MAX_REGIONS = 16;
int takeChanged(Region *out, int max);
// As toYuv420(), for just one region of the canvas into the same place in
// `out`. Widened to even edges, which YUV 4:2:0's shared colour needs.
bool toYuv420(uint8_t *out, size_t outBytes, const Region &r);

// Regions pushed to the panel now, each as it is, outside the dirty list -
// for a plot that knows the few small places it changed, which flush()'s
// sixteen merged regions would have made one box of nearly the whole plot.
// A transfer is 0.085ms and 53ns a pixel, measured: twenty small boxes cost a
// fifth of the plot pushed whole. Kept for the encoder, as markDirty() would.
void pushRects(const Region *rects, int n);

// A band `w` pixels wide and `rows` tall, from `pixels` - one row after
// another, anywhere a DMA can read, 64-byte aligned - straight to the panel
// with its top-left at (x, y), past the canvas: the push started, and then -
// before `pixels` is touched again, or another push started - waited for, for
// the caller to draw the next band while this one goes. One push at a time,
// and the canvas's flushes waiting their turn behind one under way.
bool pushBandStart(const uint16_t *pixels, int x, int y, int w, int rows);
bool pushBandWait();
// The task holding the turn at the PPA - a band's push under way, or a
// blit - for a hang's report: "" if none.
const char *pushTurnHolder();
// The time the pushes since the last call took, start to finish, and how
// many there were.
void pushStats(uint32_t &busyUs, uint32_t &count);
// The canvas's own work at the PPA since the last call, for the [perf] line -
// apart from pushStats(), which the 3D bench reads and resets: its blits to
// the panel and its fills, how many and how long the CPU waited on them, the
// pixels the blits came to, and the cache written back for them.
struct PpaPerf {
    uint32_t blits = 0, fills = 0;
    uint64_t blitUs = 0, fillUs = 0, blitPixels = 0, syncUs = 0;
};
#if defined(BENCH3D) || !defined(RELEASE_BUILD)
// Not in a released image: the [perf] line's tail, which reads it, is a
// developer's, as the bench is.
PpaPerf takePpaPerf();
#endif

// A big rect of the canvas - the plot's column, the whole screen - pushed
// through the chip's own memory rather than read by the PPA from the PSRAM:
// copied 16 rows at a time into one of two strips there, and each pushed as
// the 3D view's bands are (pushBandStart()) while the next is copied. The PPA
// then reads 36-byte pieces from internal RAM, and only its writes go to
// the PSRAM - about 20ns a pixel where blitRect()'s is 46, measured on the
// 3D view's bands. A height that isn't a whole number of strips has its last
// strip 16 rows up from the bottom, a few rows pushed twice.
//
// The strips are taken for the push and given back after it, and only with
// enough of that memory left for the WiFi: two 40KB blocks for the whole
// width, or failing that two halves 640 pixels wide; `widest` caps them, 0
// for as wide as the rect. False - nothing pushed - when they can't be had,
// the rect is under 16 rows or a half strip under 200 pixels, the PPA isn't
// there or has been given up, or the 3D view is open; or should the PPA
// refuse a strip partway, the rest left unpushed. For the caller to push it
// with blitRect()'s way then. The canvas's cache is left as it was: its
// rows still to be written back by the next flush, as ever.
//
// For the bench to measure, for now - "##=X" - before flush() takes it up.
// And before it does, the internal RAM it leaves for the WiFi is to be set
// from what is measured, not the guess it is now: "##=X" with the polls
// going says the least left while the strips were held, and the [perf]
// line's lowest over a soak what else takes it. Nor should flush() take the
// strips and give them back for every push, from a heap whose largest block
// is down to 30KB around the 3D view: two kept from boot, or one pool with
// the 3D view's bands - deeper bands for it too - would split it no further.
struct StripPerf {
    int strips = 0, stripW = 0;  // how many pushed, and the widest
    uint32_t allocUs = 0, copyUs = 0, waitUs = 0, totalUs = 0;
    size_t freeBefore = 0, largestBefore = 0;  // internal RAM's, as they were
    size_t freeHeld = 0;  // and the least of it free with the strips taken
};
bool pushStrips(int x, int y, int w, int h, StripPerf *perf = nullptr, int widest = 0);

#ifdef BENCH3D
// The PPA given up, as though a transfer had never finished - for the bench
// to try the CPU's pushes in its place.
void benchGiveUpPpa();
// Both halves in one, for the bench: `client` 0 or 1, by the core.
bool pushBand(const uint16_t *pixels, int x, int y, int w, int rows, int client);
// The panel's pixels for (x, y, w, h), read back from its framebuffer and
// turned to the canvas's way up and byte order, as dumpToSerial() reads them:
// into `out`, w * h of them, a row after another. For the bench to set one
// way of pushing against another.
void benchReadPanel(int x, int y, int w, int h, uint16_t *out);
#endif

// A part of the screen - x, y, w, h - whose pixels the panel holds rather
// than the canvas, as the 3D view's are, for a screenshot to take from the
// panel instead; w 0 for none.
void setLiveRect(int x, int y, int w, int h);

// Writes the canvas to Serial as a screenshot, for tools/screenshot.py: a
// header line, then the raw 1280x720 RGB565 pixels as the canvas holds them.
// The canvas is landscape whatever the panel's rotation, so this is exactly
// what is on screen, the right way up. Given up on a host that stops reading
// part way, some two seconds after it does.
void dumpToSerial();


// --- Page mode (Overpass, 27 Nov 2026) -------------------------------------------------------------
// The panel's framebuffer pages (three, or two), as on the 16-bit machines: one shown while another
// is drawn straight into, in the panel's own layout (portrait, native RGB565: no rotating copy), then
// flipped at vsync. The canvas's flushes go to every page, so a screen draws only its moving part
// into the page. Unavailable (false) when M5GFX was built with one framebuffer.
bool pagesAvailable();
// Into page mode: the hidden pages made the same as the one shown.
bool pagesBegin();
bool pagesActive();
// The hidden page to draw into next, the one shown longest ago, once the panel has let it go
// (with two pages, a frame or two after the last flip; with three, as a rule at once); nullptr
// outside page mode.
uint16_t *pageBack();
// Where screen pixel (x, y) is in a page, for the screen's present rotation:
// base + x * xStride + y * yStride.
void pageLayout(uint16_t *page, uint16_t *&base, int &xStride, int &yStride);
// A sprite over a page, the screen's way up: draw at screen (x, y) and the pixel lands where
// pageLayout() says, in the panel's byte order (its rotation found once by drawing a pixel and
// looking). No clip set. nullptr if no rotation fits.
M5Canvas *pageCanvas(uint16_t *page);
// Show the hidden page from the next frame (its cache written back first).
void pageFlip(int x = 0, int y = 0, int w = 0, int h = 0);
// Out of page mode: page 0 shown again, the same as the last page shown.
void pagesEnd();
// How many times the pages have been written other than by their screen's own drawing - a flush
// of the canvas into them all, pagesBegin()'s copy - since boot: when it has changed, a screen
// that remembers what its pages hold (globe::PageMemory) has to forget it.
uint32_t pageWrites();

}  // namespace screen
