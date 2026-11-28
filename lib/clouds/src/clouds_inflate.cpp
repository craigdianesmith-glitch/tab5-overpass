// The inflate (clouds_inflate.h). Huffman codes decode through a 10-bit table, the longer ones
// (rare) canonically bit by bit, as Mark Adler's puff does; the output goes through a 64 KB
// window handed to the sink in pieces of at least 32 KB.
#include "clouds_inflate.h"

#include <cstring>

namespace clouds {
namespace {

constexpr int kFast = 10;
constexpr uint32_t kWinMask = kInflateWindow - 1;

struct Bits {
    const InflateIo *io;
    const uint8_t *p = nullptr, *end = nullptr;
    uint32_t buf = 0;
    int cnt = 0;
    int over = 0;  // zero bytes made up past the end (peeks may need some; consuming them is an error)
    bool eof = false;

    uint8_t byte() {
        while (p == end) {
            if (!eof) {
                const size_t n = io->next(io->ctx, &p);
                if (n) {
                    end = p + n;
                    continue;
                }
                eof = true;
            }
            ++over;
            return 0;
        }
        return *p++;
    }
    // n <= 25
    void need(int n) {
        while (cnt < n) {
            buf |= (uint32_t)byte() << cnt;
            cnt += 8;
        }
    }
    void drop(int n) {
        buf >>= n;
        cnt -= n;
    }
    uint32_t get(int n) {
        if (n == 0) return 0;
        need(n);
        const uint32_t v = buf & ((1u << n) - 1);
        drop(n);
        return v;
    }
    bool overrun() const { return over * 8 > cnt; }
};

struct Huff {
    uint16_t fast[1 << kFast];  // (length << 9) | symbol; 0: longer than kFast bits
    uint16_t count[16];
    uint16_t sym[288];
};

// False for an over-subscribed set of lengths. Incomplete codes are allowed (a lone distance
// code is legal); a code that isn't in one fails when decoded.
bool build(Huff &h, const uint8_t *len, int n) {
    memset(h.count, 0, sizeof h.count);
    for (int s = 0; s < n; ++s) h.count[len[s]]++;
    h.count[0] = 0;
    int left = 1;
    for (int l = 1; l < 16; ++l) {
        left = (left << 1) - h.count[l];
        if (left < 0) return false;
    }
    uint16_t offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; ++l) offs[l + 1] = offs[l] + h.count[l];
    for (int s = 0; s < n; ++s)
        if (len[s]) h.sym[offs[len[s]]++] = (uint16_t)s;
    memset(h.fast, 0, sizeof h.fast);
    uint32_t next[16];
    uint32_t code = 0;
    for (int l = 1; l < 16; ++l) {
        code = (code + (l > 1 ? h.count[l - 1] : 0)) << 1;
        next[l] = code;
    }
    for (int s = 0; s < n; ++s) {
        const int l = len[s];
        if (!l) continue;
        const uint32_t c = next[l]++;
        if (l > kFast) continue;
        uint32_t r = 0;
        for (int i = 0; i < l; ++i) r |= ((c >> i) & 1u) << (l - 1 - i);
        for (uint32_t i = r; i < (1u << kFast); i += 1u << l) h.fast[i] = (uint16_t)((l << 9) | s);
    }
    return true;
}

// The next symbol, or -1 for a code that isn't in the set.
inline int decode(Bits &b, const Huff &h) {
    b.need(kFast);
    const uint16_t e = h.fast[b.buf & ((1u << kFast) - 1)];
    if (e) {
        b.drop(e >> 9);
        return e & 511;
    }
    b.need(15);
    uint32_t bits = b.buf;
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; ++l) {
        code |= (int)(bits & 1u);
        bits >>= 1;
        const int count = h.count[l];
        if (code - count < first) {
            b.drop(l);
            return h.sym[index + (code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

struct Adler {
    uint32_t a = 1, b = 0;
    void add(const uint8_t *p, size_t n) {
        while (n) {
            size_t k = n < 5552 ? n : 5552;
            n -= k;
            while (k--) {
                a += *p++;
                b += a;
            }
            a %= 65521u;
            b %= 65521u;
        }
    }
    uint32_t value() const { return (b << 16) | a; }
};

// Through the window to the sink.
struct WindowOut {
    const InflateIo *io;
    uint8_t *win;
    uint32_t pos = 0, flushed = 0;
    Adler adler;
    bool stopped = false;
    const char *why = "stopped by the reader";

    void flush() {
        while (flushed != pos && !stopped) {
            const uint32_t at = flushed & kWinMask;
            uint32_t n = pos - flushed;
            if (at + n > kInflateWindow) n = (uint32_t)kInflateWindow - at;
            adler.add(win + at, n);
            if (!io->sink(io->ctx, win + at, n)) stopped = true;
            flushed += n;
        }
    }
    inline void put(uint8_t v) { win[pos++ & kWinMask] = v; }
    inline void copy(uint32_t len, uint32_t dist) {
        uint32_t s = pos - dist;
        const uint32_t d0 = pos & kWinMask, s0 = s & kWinMask;
        if (d0 + len <= kInflateWindow && s0 + len <= kInflateWindow) {
            uint8_t *d = win + d0;
            const uint8_t *q = win + s0;
            for (uint32_t i = 0; i < len; ++i) d[i] = q[i];  // forward: overlapping copies repeat
            pos += len;
            return;
        }
        while (len--) win[pos++ & kWinMask] = win[s++ & kWinMask];
    }
    inline void maybeFlush() {
        if (pos - flushed >= kInflateWindow / 2) flush();
    }
    void finish() { flush(); }
};

// Straight into one buffer: no window, nothing copied.
struct FlatOut {
    uint8_t *dst;
    uint32_t cap;
    uint32_t pos = 0;
    Adler adler;
    bool stopped = false;
    const char *why = "more data than the buffer holds";

    inline void put(uint8_t v) {
        if (pos < cap) dst[pos++] = v;
        else stopped = true;
    }
    inline void copy(uint32_t len, uint32_t dist) {
        if (len > cap - pos) {
            stopped = true;
            return;
        }
        uint8_t *d = dst + pos;
        const uint8_t *q = d - dist;
        for (uint32_t i = 0; i < len; ++i) d[i] = q[i];
        pos += len;
    }
    inline void maybeFlush() {}
    void finish() { adler.add(dst, pos); }
};

const uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                               35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
const uint8_t kClOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

template <class Out>
const char *codes(Bits &bits, Out &out, const Huff &lit, const Huff &dist) {
    for (;;) {
        if (bits.over > 4) return "the compressed data ends early";
        int s = decode(bits, lit);
        if (s < 0) return "a bad literal/length code";
        if (s < 256) {
            out.put((uint8_t)s);
        } else if (s == 256) {
            return nullptr;
        } else {
            s -= 257;
            if (s >= 29) return "a bad length symbol";
            const uint32_t len = kLenBase[s] + bits.get(kLenExtra[s]);
            const int ds = decode(bits, dist);
            if (ds < 0 || ds >= 30) return "a bad distance code";
            const uint32_t d = kDistBase[ds] + bits.get(kDistExtra[ds]);
            if (d > out.pos || d > 32768) return "a distance too far back";
            out.copy(len, d);
        }
        out.maybeFlush();
        if (out.stopped) return out.why;
    }
}

template <class Out>
const char *inflateCore(Bits &bits, Out &out, uint8_t *tables, size_t *outBytes) {
    if (outBytes) *outBytes = 0;

    const uint32_t cmf = bits.get(8), flg = bits.get(8);
    if ((cmf & 15) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0) return "not a zlib stream";
    if (flg & 0x20) return "a zlib preset dictionary (not used by PNG)";

    Huff &lit = *reinterpret_cast<Huff *>(tables);
    Huff &dist = *reinterpret_cast<Huff *>(tables + sizeof(Huff));
    const char *err = nullptr;
    bool last = false;
    while (!last && !err) {
        last = bits.get(1) != 0;
        const uint32_t type = bits.get(2);
        if (type == 0) {
            bits.drop(bits.cnt & 7);
            const uint32_t len = bits.get(16), nlen = bits.get(16);
            if ((len ^ 0xffffu) != nlen) return "a stored block's length is corrupt";
            for (uint32_t i = 0; i < len; ++i) {
                out.put((uint8_t)bits.get(8));
                out.maybeFlush();
                if (out.stopped) return out.why;
            }
            if (bits.overrun()) return "the compressed data ends early";
        } else if (type == 1) {
            uint8_t len[288];
            int s = 0;
            for (; s < 144; ++s) len[s] = 8;
            for (; s < 256; ++s) len[s] = 9;
            for (; s < 280; ++s) len[s] = 7;
            for (; s < 288; ++s) len[s] = 8;
            build(lit, len, 288);
            for (s = 0; s < 30; ++s) len[s] = 5;
            build(dist, len, 30);
            err = codes(bits, out, lit, dist);
        } else if (type == 2) {
            const int nlen = (int)bits.get(5) + 257, ndist = (int)bits.get(5) + 1, ncode = (int)bits.get(4) + 4;
            if (nlen > 286 || ndist > 30) return "a dynamic block's counts are corrupt";
            uint8_t len[320];
            memset(len, 0, 19);
            for (int i = 0; i < ncode; ++i) len[kClOrder[i]] = (uint8_t)bits.get(3);
            if (!build(lit, len, 19)) return "a dynamic block's code-length code is corrupt";
            int i = 0;
            while (i < nlen + ndist) {
                int s = decode(bits, lit);
                if (s < 0) return "a bad code length";
                if (s < 16) {
                    len[i++] = (uint8_t)s;
                    continue;
                }
                uint8_t v = 0;
                int rep;
                if (s == 16) {
                    if (i == 0) return "a code-length repeat with nothing before it";
                    v = len[i - 1];
                    rep = 3 + (int)bits.get(2);
                } else if (s == 17) {
                    rep = 3 + (int)bits.get(3);
                } else {
                    rep = 11 + (int)bits.get(7);
                }
                if (i + rep > nlen + ndist) return "code lengths run past their count";
                while (rep--) len[i++] = v;
            }
            if (bits.overrun()) return "the compressed data ends early";
            if (len[256] == 0) return "a dynamic block without an end code";
            if (!build(lit, len, nlen)) return "an over-subscribed literal/length code";
            if (!build(dist, len + nlen, ndist)) return "an over-subscribed distance code";
            err = codes(bits, out, lit, dist);
        } else {
            return "a block of the reserved type 3";
        }
    }
    if (err) return err;
    out.finish();
    if (outBytes) *outBytes = out.pos;
    if (out.stopped) return out.why;
    bits.drop(bits.cnt & 7);
    uint32_t want = 0;
    for (int i = 0; i < 4; ++i) want = (want << 8) | bits.get(8);
    if (bits.overrun()) return "the stream ends before its checksum";
    if (want != out.adler.value()) return "the Adler-32 checksum doesn't match";
    return nullptr;
}

}  // namespace

static_assert(2 * sizeof(Huff) <= kInflateTables, "the tables fit their scratch");

const char *inflateZlib(const InflateIo &io, uint8_t *scratch, size_t *outBytes) {
    Bits bits;
    bits.io = &io;
    WindowOut out;
    out.io = &io;
    out.win = scratch;
    return inflateCore(bits, out, scratch + kInflateWindow, outBytes);
}

const char *inflateZlibTo(size_t (*next)(void *ctx, const uint8_t **p), void *ctx, uint8_t *dst, size_t cap,
                          uint8_t *tables, size_t *outBytes) {
    InflateIo io{next, nullptr, ctx};
    Bits bits;
    bits.io = &io;
    FlatOut out;
    out.dst = dst;
    out.cap = (uint32_t)cap;
    return inflateCore(bits, out, tables, outBytes);
}

namespace {
struct CrcTable {
    uint32_t t[256];
    constexpr CrcTable() : t() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
    }
};
constexpr CrcTable kCrc;
}  // namespace

uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n) {
    crc = ~crc;
    while (n--) crc = kCrc.t[(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}

}  // namespace clouds
