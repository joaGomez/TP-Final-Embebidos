#include "hal/led_matrix.h"
#include "mcal/ftm_dma.h"
#include <string.h>

/* =========================================================================
 * TODO: VERIFICAR CLOCK DE FTM0 Y AJUSTAR SI CAMBIA LA CONFIGURACIÓN DE RELOJ
 *   En MK64F, FTM0 con CLKS(1) usa el System/Bus Clock:
 *     - Si Core = 100 MHz -> Bus/FTM = 50 MHz (MOD = 61, T0H = 18, T1H = 40)
 *     - Si Core = 120 MHz -> Bus/FTM = 60 MHz (MOD = 74, T0H = 21, T1H = 48)
 *
 *   Fórmulas para 800 kHz (T = 1.25 us):
 *     MOD = (FTM_CLK_HZ / 800000) - 1
 *     T0H = FTM_CLK_HZ * 0.35 us
 *     T1H = FTM_CLK_HZ * 0.80 us
 * ========================================================================= */
#define FTM_CLK_HZ              50000000u   // Cambiar a 60000000u si BusClock = 60 MHz

#define WS2812_BITS_PER_LED     24u
#define WS2812_RESET_SLOTS      50u         // 50 * 1.25 us = 62.5 us (> 50 us reset)
#define WS2812_DMA_BUF_LEN      ((MATRIX_LEDS * WS2812_BITS_PER_LED) + WS2812_RESET_SLOTS)

#define WS2812_PWM_MOD          ((FTM_CLK_HZ / 800000u) - 1u)
#define WS2812_T0H              ((uint16_t)((FTM_CLK_HZ / 1000000u) * 35u / 100u)) // ~0.35 us
#define WS2812_T1H              ((uint16_t)((FTM_CLK_HZ / 1000000u) * 80u / 100u)) // ~0.80 us

#define MAX_PEOPLE_PER_FLOOR  4u

/* Brillo moderado para no saturar corriente USB/fuente */
static const rgb_t COLOR_OFF     = {0u,  0u,  0u};
static const rgb_t COLOR_FLOOR_1 = {0u,  20u, 0u};   // Verde
static const rgb_t COLOR_FLOOR_2 = {0u,  12u, 24u};  // Cian/Azul
static const rgb_t COLOR_FLOOR_3 = {24u, 10u, 0u};   // Ámbar/Naranja
static const rgb_t COLOR_HIGHLIGHT = {30u, 30u, 30u}; // Destello suave en el último ingreso

/* Buffers estáticos en RAM */
static rgb_t    s_framebuffer[MATRIX_LEDS];
static uint16_t s_dma_pwm_buf[WS2812_DMA_BUF_LEN];

/* Mapeo (x, y) -> índice lineal en matriz 8x8 zig-zag (serpentina) */
static uint8_t xy_to_index(uint8_t x, uint8_t y) {
    if ((y & 1u) == 0u) {
        return (uint8_t)((y * MATRIX_COLS) + x);
    } else {
        return (uint8_t)((y * MATRIX_COLS) + (MATRIX_COLS - 1u - x));
    }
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
    memset(s_framebuffer, 0, sizeof(s_framebuffer));
    memset(s_dma_pwm_buf, 0, sizeof(s_dma_pwm_buf));

    if (!ftmDma_Init(WS2812_PWM_MOD)) {
        return false;
    }

    ledMatrixShow();
    return true;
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

void ledMatrixUpdateFloors(const uint8_t floor_counts[NUM_FLOORS], int8_t updated_floor)
{
    static const rgb_t floor_colors[NUM_FLOORS] = {
        COLOR_FLOOR_1,
        COLOR_FLOOR_2,
        COLOR_FLOOR_3
    };

    memset(s_framebuffer, 0, sizeof(s_framebuffer));

    for (uint8_t floor = 0u; floor < NUM_FLOORS; floor++) {
        uint8_t count = floor_counts[floor];
        if (count > MAX_PEOPLE_PER_FLOOR) {
            count = MAX_PEOPLE_PER_FLOOR;
        }

        uint8_t col_start = floor * 2u;

        for (uint8_t p = 0u; p < count; p++) {
            uint8_t row_base = p * 2u;

            rgb_t color = floor_colors[floor];
            if ((int8_t)floor == updated_floor && p == (uint8_t)(count - 1u)) {
                color = COLOR_HIGHLIGHT;
            }

            for (uint8_t dy = 0u; dy < 2u; dy++) {
                for (uint8_t dx = 0u; dx < 2u; dx++) {
                    uint8_t x = col_start + dx;
                    uint8_t y = row_base + dy;
                    s_framebuffer[xy_to_index(x, y)] = color;
                }
            }
        }
    }

    encode_framebuffer_to_pwm();
    ftmDma_StartTransfer(s_dma_pwm_buf, WS2812_DMA_BUF_LEN);
}

void ledMatrixShow(void) {
    //if (ftmDma_IsBusy()) {        /* Dejar comentado si sincronizamos desde task_Display */
    //    return;
    //}
    encode_framebuffer_to_pwm();
    ftmDma_StartTransfer(s_dma_pwm_buf, WS2812_DMA_BUF_LEN);
}

bool ledMatrixIsBusy(void) {
    return ftmDma_IsBusy();
}