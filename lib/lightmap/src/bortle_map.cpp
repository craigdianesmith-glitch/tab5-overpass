#include "bortle_map.h"

#include <stdint.h>

namespace lightmap {
namespace {
#include "bortle_table.inc"
}  // namespace

int bortleAt(double lat, double lon) {
    if (!(lat == lat) || !(lon == lon)) return 5;  // NaN: a suburban sky, the old default
    int row = (int)((90 - lat) / BORTLE_STEP), col = (int)((lon + 180) / BORTLE_STEP);
    row = row < 0 ? 0 : row >= BORTLE_ROWS ? BORTLE_ROWS - 1 : row;
    col = ((col % BORTLE_COLS) + BORTLE_COLS) % BORTLE_COLS;
    const uint8_t *p = BORTLE_RUNS + BORTLE_ROW_AT[row], *end = BORTLE_RUNS + BORTLE_ROW_AT[row + 1];
    for (int at = 0; p < end;) {
        const int b = 1 + (*p >> 4);
        int length = *p++ & 0x0F;
        if (length == 0) {
            length = p[0] | p[1] << 8;
            p += 2;
        }
        if (col < (at += length)) return b;
    }
    return 1;
}

}  // namespace lightmap
