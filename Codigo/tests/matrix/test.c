// cc -Isource tests/matrix/test.c source/hal/led_matrix.c -o /tmp/test-matrix && /tmp/test-matrix
#include <assert.h>
#include "app/occupancy.h"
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

static unsigned wirePixel(unsigned idx) {
    unsigned grb = 0;
    for (unsigned i = 0; i < 24; ++i) {
        unsigned width = samples[24*idx+i];
        assert(width == 20 || width == 40);
        grb = (grb << 1) | (width == 40);
    }
    return grb;
}

// El primer LED de cada fila está a la izquierda, incluso en las filas pares.
static unsigned pixel(unsigned x, unsigned y) {
    return wirePixel(8*y + x);
}

// Secuencia real de ingresos alternando pisos. Cada trama solo puede
// modificar dos LEDs y debe conservar todos los bloques anteriores.
static void checkArrivals(void) {
    static const unsigned sequence[] = {
        0, 1, 2,  1, 2, 0,  2, 0, 1,  0, 2, 1
    };
    static const unsigned expected[] = {
        0x140000, 0x0000c8, 0x001400, // verde, azul, rojo
        0xb4c800, 0x0014c8, 0x141400, // amarillo, magenta, amarillo
        0x0000c8, 0x001400, 0x0000c8, // azul, rojo, azul
        0x141414, 0xc8c8c8, 0xc8c8c8
    };
    uint8_t counts[3] = {0};
    unsigned frame[64] = {[6] = 0x141400, [7] = 0x141400};
    for (unsigned n = 0; n < 12; ++n) {
        unsigned floor = sequence[n];
        unsigned first = 16 * counts[floor] + 2 * floor;
        ++counts[floor];
        for (unsigned row = 0; row < 2; ++row) {
            busy = false;
            if (row == 0) ledMatrixShowFirstRow(counts, floor);
            else ledMatrixUpdateFloors(counts);
            assert(busy);
            frame[first + 8*row] = frame[first + 8*row + 1] = expected[n];
            for (unsigned i = 0; i < 64; ++i) assert(wirePixel(i) == frame[i]);
        }
    }
}

static void checkExits(void) {
    bool inside[MAX_USERS] = {false};
    uint8_t counts[NUM_FLOORS] = {0};
    assert(toggleOccupancy(&inside[5], &counts[1]) == FLOOR_ENTERED);
    for (unsigned i = 0; i < 4; ++i)
        assert(toggleOccupancy(&inside[i], &counts[0]) == FLOOR_ENTERED);
    assert(toggleOccupancy(&inside[4], &counts[0]) == FLOOR_FULL);
    assert(!inside[4] && counts[0] == 4);
    assert(toggleOccupancy(&inside[1], &counts[0]) == FLOOR_EXITED);
    assert(!inside[1] && counts[0] == 3 && counts[1] == 1);
    busy = false;
    ledMatrixUpdateFloors(counts);
    assert(pixel(0,5) == 0x001400 && !pixel(0,6) && !pixel(1,7));
    assert(pixel(2,0) == 0x0000c8 && pixel(6,0) == 0x141400);
    assert(toggleOccupancy(&inside[1], &counts[0]) == FLOOR_ENTERED);
    assert(counts[0] == 4);
    assert(toggleOccupancy(&inside[5], &counts[1]) == FLOOR_EXITED);
    assert(counts[1] == 0 && counts[0] == 4);
}

int main(void) {
    assert(ledMatrixInit() && !transfers);
    ledMatrixSetPixel(0, 0, (rgb_t){1,2,3});
    ledMatrixShow();
    assert(pixel(0,0) == 0x020103);
    ledMatrixClear();
    ledMatrixShow();
    assert(transfers == 1 && pixel(0,0) == 0x020103);
    // Valores GRB que deben recibir los WS2812B de cada piso.
    const unsigned floor_grb[3][4] = {
        {0x140000, 0x141400, 0x001400, 0x141414},
        {0x0000c8, 0xb4c800, 0x0000c8, 0xc8c8c8},
        {0x001400, 0x0014c8, 0x0000c8, 0xc8c8c8}
    };
    unsigned partialFrames = 0;
    for (unsigned n = 0; n < 125; ++n) {
        uint8_t counts[] = {n%5, n/5%5, n/25};
        busy = false;
        ledMatrixUpdateFloors(counts);
        assert(transfers == n+2+partialFrames);
        if (n == 2) {
            // Dos ingresos en piso 1: cuatro filas contiguas en la trama física.
            const unsigned positions[] = {0, 1, 8, 9, 16, 17, 24, 25};
            for (unsigned i = 0; i < 8; ++i) assert(wirePixel(positions[i]) == (i < 4 ? 0x140000 : 0x141400));
            assert(wirePixel(14) == 0 && wirePixel(15) == 0);
        }
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x) {
                if (x >= 6) assert(pixel(x,y) == (y == 0 ? 0x141400 : 0));
                else {
                    unsigned floor = x / 2;
                    unsigned expected = y < 2 * counts[floor] ? floor_grb[floor][y/2] : 0;
                    assert(pixel(x,y) == expected);
                }
            }
        for (unsigned floor = 0; floor < 3; ++floor) {
            if (!counts[floor]) continue;
            busy = false;
            ledMatrixShowFirstRow(counts, floor);
            ++partialFrames;
            for (unsigned y = 0; y < 8; ++y) {
                for (unsigned x = 0; x < 8; ++x) {
                    unsigned f = x / 2;
                    unsigned expected = y == 0 ? 0x141400 : 0;
                    if (f < 3) {
                        unsigned rows = 2 * counts[f] - (f == floor);
                        expected = y < rows ? floor_grb[f][y/2] : 0;
                    }
                    assert(pixel(x,y) == expected);
                }
            }
        }
    }
    assert(partialFrames == 300);
    busy = false;
    ledMatrixUpdateFloors((const uint8_t[]){5, 255, 9});
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 6; ++x)
            assert(pixel(x,y) == floor_grb[x/2][y/2]);
    // Verificar los ocho bits del azul sin alterar rojo ni verde.
    for (unsigned b = 0; b <= 255; ++b) {
        busy = false;
        ledMatrixClear();
        ledMatrixSetPixel(2, 0, (rgb_t){20, 0, b});
        ledMatrixSetPixel(3, 0, (rgb_t){0, 0, b});
        ledMatrixShow();
        assert(pixel(2, 0) == (0x001400 | b));
        assert(pixel(3, 0) == b);
    }
    checkArrivals();
    checkExits();
}
