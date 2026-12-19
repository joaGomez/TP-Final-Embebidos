#include "hal/led_matrix.h"
#include "mcal/ftm_dma.h"
#include <string.h>

/* Bus de 50 MHz: 62 cuentas = 1,24 us por bit. El margen al final
 * mantiene DIN bajo más de 300 us aun con la carga diferida de C0V. */
#define WS2812_PWM_MOD          61u
#define WS2812_T0H              20u
#define WS2812_T1H              40u
#define WS2812_BITS_PER_LED     24u
#define WS2812_RESET_SLOTS      256u
#define WS2812_DMA_BUF_LEN      ((MATRIX_LEDS * WS2812_BITS_PER_LED) + WS2812_RESET_SLOTS)

#define MAX_PEOPLE_PER_FLOOR  4u

/* Azul al máximo para compensar su baja intensidad en la matriz. */
static const rgb_t COLOR_POWER = {20u, 20u, 0u}; // Amarillo en columnas 7 y 8
// Cada fila de la tabla enumera los ocupantes de abajo hacia arriba.
static const rgb_t FLOOR_COLORS[NUM_FLOORS][MAX_PEOPLE_PER_FLOOR] = {
    [FLOOR_1] = {{0,20,0}, {20,20,0}, {20,0,0}, {20,20,20}},
    [FLOOR_2] = {{0,0,200}, {200,180,0}, {0,0,200}, {200,200,200}},
    [FLOOR_3] = {{20,0,0}, {20,0,200}, {0,0,200}, {200,200,200}}
};

/* Buffers estáticos en RAM */
static rgb_t    s_framebuffer[MATRIX_LEDS];
static uint32_t s_dma_pwm_buf[WS2812_DMA_BUF_LEN];

/* La cadena comienza abajo a la izquierda. Todas las filas avanzan hacia la derecha. */
static uint8_t xy_to_index(uint8_t x, uint8_t y) {
    return (uint8_t)(y * MATRIX_COLS + x);
}

/* Convierte el framebuffer RGB (orden GRB) al buffer PWM para eDMA */
static void encode_framebuffer_to_pwm(void) {
    uint32_t out_idx = 0u;

    for (uint32_t i = 0u; i < MATRIX_LEDS; i++) {
        /* WS2812B transmite en orden: G (7..0), R (7..0), B (7..0) */
        uint32_t grb = ((uint32_t)s_framebuffer[i].g << 16u) |
                       ((uint32_t)s_framebuffer[i].r << 8u)  |
                       ((uint32_t)s_framebuffer[i].b);

        for (int8_t bit = 23; bit >= 0; bit--) {
            s_dma_pwm_buf[out_idx++] = ((grb >> (uint8_t)bit) & 1u) ? WS2812_T1H : WS2812_T0H;
        }
    }

    /* Slots finales en 0 para generar el pulso de RESET (> 50 us) */
    for (uint32_t r = 0u; r < WS2812_RESET_SLOTS; r++) {
        s_dma_pwm_buf[out_idx++] = 0u;
    }
}

bool ledMatrixInit(void) {
    ledMatrixClear();
    return ftmDma_Init(WS2812_PWM_MOD);
}

void ledMatrixClear(void) {
    memset(s_framebuffer, 0, sizeof(s_framebuffer));
}

void ledMatrixSetPixel(uint8_t x, uint8_t y, rgb_t color) {
    if ((x >= MATRIX_COLS) || (y >= MATRIX_ROWS)) {
        return;
    }
    s_framebuffer[xy_to_index(x, y)] = color;
}

void ledMatrixShowFirstRow(const uint8_t floor_counts[NUM_FLOORS], uint8_t enteringFloor)
{
    ledMatrixClear();
    ledMatrixSetPixel(6u, 0u, COLOR_POWER);
    ledMatrixSetPixel(7u, 0u, COLOR_POWER);

    // Dos columnas por piso, dos filas por persona desde la base.
    for (uint8_t floor = 0; floor < NUM_FLOORS; ++floor) {
        uint8_t count = floor_counts[floor];
        if (count > MAX_PEOPLE_PER_FLOOR) count = MAX_PEOPLE_PER_FLOOR;
        uint8_t x = 2u * floor;
        uint8_t rows = 2u * count;
        if (floor == enteringFloor && rows > 0u) --rows;
        for (uint8_t y = 0; y < rows; ++y) {
            const rgb_t color = FLOOR_COLORS[floor][y / 2u];
            ledMatrixSetPixel(x, y, color);
            ledMatrixSetPixel(x + 1u, y, color);
        }
    }

    ledMatrixShow();
}

void ledMatrixUpdateFloors(const uint8_t floor_counts[NUM_FLOORS]) {
    // Ningún piso pendiente de completar.
    ledMatrixShowFirstRow(floor_counts, NUM_FLOORS);
}

void ledMatrixShow(void) {
    if (ftmDma_IsBusy()) return;
    encode_framebuffer_to_pwm();
    ftmDma_StartTransfer(s_dma_pwm_buf, WS2812_DMA_BUF_LEN);
}

bool ledMatrixIsBusy(void) {
    return ftmDma_IsBusy();
}
