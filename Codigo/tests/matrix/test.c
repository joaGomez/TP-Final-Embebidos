// cc -Isource tests/matrix/test.c source/hal/led_matrix.c -o /tmp/test-matrix && /tmp/test-matrix
#include <assert.h>
#include <string.h>
#include "hal/led_matrix.h"
#include "mcal/ftm_dma.h"

static bool busy;
static unsigned transfers;
static const uint32_t *samples;
bool ftmDma_Init(uint16_t mod) { assert(mod == 61); return true; }
bool ftmDma_IsBusy(void) { return busy; }
void ftmDma_StartTransfer(const uint32_t *buf, uint32_t len) {
    assert(!busy && len == 1792);
    for (unsigned i = 1536; i < len; ++i) assert(buf[i] == 0);
    samples = buf;
    busy = true;
    ++transfers;
}

static unsigned pixel(unsigned x, unsigned y) {
    unsigned idx = y * 8 + ((y & 1) ? 7-x : x);
    unsigned grb = 0;
    for (unsigned i = 0; i < 24; ++i) {
        unsigned width = samples[24*idx+i];
        assert(width == 20 || width == 40);
        grb = (grb << 1) | (width == 40);
    }
    return grb;
}

int main(void) {
    assert(ledMatrixInit() && !transfers);
    ledMatrixSetPixel(0, 0, (rgb_t){1,2,3});
    ledMatrixShow();
    assert(pixel(0,0) == 0x020103);
    ledMatrixClear();
    ledMatrixShow();
    assert(transfers == 1 && pixel(0,0) == 0x020103);
    for (unsigned n = 0; n < 125; ++n) {
        uint8_t counts[] = {n%5, n/5%5, n/25};
        busy = false;
        ledMatrixUpdateFloors(counts, n%3);
        assert(transfers == n+2);
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x) {
                if (x >= 6) assert(pixel(x,y) == (y == 0 ? 0x000014 : 0));
                else assert((pixel(x,y) != 0) == (y < 2*counts[x/2]));
            }
    }
}
