// The PNG decode (clouds.h): the chunks walked in place, the IDATs' zlib stream inflated
// (clouds_inflate.cpp) row by row through PNG's filters, each row turned to grey as it completes.
#include <cstdlib>
#include <cstring>

#include "clouds.h"
#include "clouds_inflate.h"

namespace clouds {
namespace {

inline uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

const uint8_t kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

struct Png {
    const uint8_t *data;
    size_t n;
    size_t at;  // the next chunk's start
    // the image
    int w, h, type, bpp;
    uint8_t lum[256];  // the palette's grey
    // the rows
    uint8_t *prev, *cur;
    size_t rowBytes, have;
    int y;
    uint8_t *grey;
    const char *err;
};

inline uint8_t luma(int r, int g, int b) { return (uint8_t)((r * 19595 + g * 38470 + b * 7471 + 0x8000) >> 16); }

// The next IDAT's data, skipping other chunks; 0 at IEND or the end.
size_t nextIdat(void *ctx, const uint8_t **p) {
    Png &s = *(Png *)ctx;
    while (s.at + 12 <= s.n) {
        const uint32_t len = be32(s.data + s.at);
        const uint8_t *type = s.data + s.at + 4;
        if (len > s.n - s.at - 12) {
            s.err = "a chunk runs past the end of the file";
            return 0;
        }
        const size_t body = s.at + 8;
        s.at = body + len + 4;
        if (!memcmp(type, "IDAT", 4)) {
            if (!len) continue;
            *p = s.data + body;
            return len;
        }
        if (!memcmp(type, "IEND", 4)) {
            s.at = s.n;
            return 0;
        }
    }
    return 0;
}

inline uint8_t paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : pb <= pc ? b : c);
}

// PNG's filters undone: d = s + the prediction from d's left (bpp before) and the row above, q.
// d may be s (in place) or below it (each s[i] is read before d[i] is written).
bool unfilter(int type, uint8_t *d, const uint8_t *s, const uint8_t *q, size_t n, int bpp) {
    switch (type) {
    case 0:
        if (d != s) memmove(d, s, n);
        return true;
    case 1:
        for (size_t i = 0; i < (size_t)bpp; ++i) d[i] = s[i];
        for (size_t i = bpp; i < n; ++i) d[i] = (uint8_t)(s[i] + d[i - bpp]);
        return true;
    case 2:
        for (size_t i = 0; i < n; ++i) d[i] = (uint8_t)(s[i] + q[i]);
        return true;
    case 3:
        for (size_t i = 0; i < (size_t)bpp; ++i) d[i] = (uint8_t)(s[i] + (q[i] >> 1));
        for (size_t i = bpp; i < n; ++i) d[i] = (uint8_t)(s[i] + ((d[i - bpp] + q[i]) >> 1));
        return true;
    case 4:
        for (size_t i = 0; i < (size_t)bpp; ++i) d[i] = (uint8_t)(s[i] + q[i]);  // paeth(0, b, 0) = b
        for (size_t i = bpp; i < n; ++i) d[i] = (uint8_t)(s[i] + paeth(d[i - bpp], q[i], q[i - bpp]));
        return true;
    }
    return false;
}

void finishRow(Png &s) {
    uint8_t *r = s.cur + 1;  // cur[0] is the filter type
    if (!unfilter(s.cur[0], r, r, s.prev + 1, s.rowBytes - 1, s.bpp)) {
        s.err = "a row with an unknown filter";
        return;
    }
    uint8_t *g = s.grey + (size_t)s.y * s.w;
    switch (s.type) {
    case 0:
        memcpy(g, r, s.w);
        break;
    case 2:
        for (int x = 0; x < s.w; ++x) g[x] = luma(r[3 * x], r[3 * x + 1], r[3 * x + 2]);
        break;
    case 3:
        for (int x = 0; x < s.w; ++x) g[x] = s.lum[r[x]];
        break;
    case 4:
        for (int x = 0; x < s.w; ++x) g[x] = r[2 * x + 1] ? r[2 * x] : 255;
        break;
    case 6:
        for (int x = 0; x < s.w; ++x) g[x] = r[4 * x + 3] ? luma(r[4 * x], r[4 * x + 1], r[4 * x + 2]) : 255;
        break;
    }
    uint8_t *t = s.prev;
    s.prev = s.cur;
    s.cur = t;
    s.have = 0;
    ++s.y;
}

bool sink(void *ctx, const uint8_t *p, size_t n) {
    Png &s = *(Png *)ctx;
    while (n) {
        if (s.y >= s.h) {
            s.err = "more image data than rows";
            return false;
        }
        size_t k = s.rowBytes - s.have;
        if (k > n) k = n;
        memcpy(s.cur + s.have, p, k);
        s.have += k;
        p += k;
        n -= k;
        if (s.have == s.rowBytes) {
            finishRow(s);
            if (s.err) return false;
        }
    }
    return true;
}

}  // namespace

bool pngSize(const uint8_t *png, size_t n, int &w, int &h) {
    if (n < 33 || memcmp(png, kSig, 8) || memcmp(png + 12, "IHDR", 4) || be32(png + 8) != 13) return false;
    w = (int)be32(png + 16);
    h = (int)be32(png + 20);
    return true;
}

const char *decodePng(const uint8_t *png, size_t n, uint8_t *grey, int w, int h) {
    int pw, ph;
    if (!pngSize(png, n, pw, ph)) return "not a PNG";
    if (pw != w || ph != h) return "a PNG of the wrong size";
    const uint8_t depth = png[24], type = png[25];
    if (depth != 8) return "not 8 bits a channel";
    if (png[26] != 0 || png[27] != 0) return "an unknown PNG compression or filter method";
    if (png[28] != 0) return "an interlaced PNG";
    static const int kChannels[7] = {1, 0, 3, 1, 2, 0, 4};
    if (type > 6 || kChannels[type] == 0) return "an unknown PNG colour type";

    Png s{};
    s.data = png;
    s.n = n;
    s.at = 33;
    s.w = w;
    s.h = h;
    s.type = type;
    s.bpp = kChannels[type];
    s.rowBytes = (size_t)w * s.bpp + 1;
    s.grey = grey;
    memset(s.lum, 0, sizeof s.lum);
    if (type == 3) {
        // The palette comes before the first IDAT.
        size_t at = 33;
        bool found = false;
        while (at + 12 <= n) {
            const uint32_t len = be32(png + at);
            if (len > n - at - 12) break;
            if (!memcmp(png + at + 4, "PLTE", 4)) {
                for (uint32_t i = 0; i < len / 3 && i < 256; ++i)
                    s.lum[i] = luma(png[at + 8 + 3 * i], png[at + 9 + 3 * i], png[at + 10 + 3 * i]);
                found = true;
                break;
            }
            if (!memcmp(png + at + 4, "IDAT", 4)) break;
            at += 12 + len;
        }
        if (!found) return "a palette PNG without its palette";
    }

    if (type == 0) {
        // Grey: the inflated rows are the image's with a filter byte before each, so they go
        // straight into grey ((w + 1) h bytes), then each row is unfiltered down into its place.
        uint8_t *tables = (uint8_t *)mem().alloc(kInflateTables + (size_t)w);
        if (!tables) return "no room for the decode's scratch";
        uint8_t *zero = tables + kInflateTables;
        memset(zero, 0, w);
        size_t got = 0;
        const char *err = inflateZlibTo(nextIdat, &s, grey, pngGreyBytes(w, h), tables, &got);
        if (!s.err && !err && got != pngGreyBytes(w, h)) err = "fewer image rows than the header says";
        for (int y = 0; y < h && !s.err && !err; ++y) {
            const uint8_t *raw = grey + (size_t)y * (w + 1);
            if (!unfilter(raw[0], grey + (size_t)y * w, raw + 1, y ? grey + (size_t)(y - 1) * w : zero, w, 1))
                err = "a row with an unknown filter";
        }
        mem().free(tables);
        return s.err ? s.err : err;
    }

    uint8_t *scratch = (uint8_t *)mem().alloc(kInflateScratch + 2 * s.rowBytes);
    if (!scratch) return "no room for the decode's scratch";
    s.prev = scratch + kInflateScratch;
    s.cur = s.prev + s.rowBytes;
    memset(s.prev, 0, s.rowBytes);  // the row above the first is zeros
    InflateIo io{nextIdat, sink, &s};
    const char *err = inflateZlib(io, scratch);
    mem().free(scratch);
    if (s.err) return s.err;
    if (err) return err;
    if (s.y != h) return "fewer image rows than the header says";
    return nullptr;
}

}  // namespace clouds
