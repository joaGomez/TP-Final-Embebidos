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

void ledMatrixUpdateFloors(const uint8_t floor_counts[NUM_FLOORS], uint8_t updated_floor) {
    /* Si el DMA anterior aún no terminó, evitamos corromper el buffer en vuelo */
    if (ftmDma_IsBusy()) {
        return;
    }

    ledMatrixClear();

    /* Distribución visual en 8 filas:
     *   FLOOR_1 -> filas 0 y 1 (Verde)
     *   fila 2  -> separador apagado
     *   FLOOR_2 -> filas 3 y 4 (Cian/Azul)
     *   fila 5  -> separador apagado
     *   FLOOR_3 -> filas 6 y 7 (Ámbar)
     */
    const uint8_t base_rows[NUM_FLOORS] = {0u, 3u, 6u};
    const rgb_t   base_colors[NUM_FLOORS] = {COLOR_FLOOR_1, COLOR_FLOOR_2, COLOR_FLOOR_3};

    for (uint8_t f = 0u; f < NUM_FLOORS; f++) {
        uint8_t count = floor_counts[f];
        if (count > MATRIX_COLS) {
            count = MATRIX_COLS; // Tope visual de barra: 8 columnas
        }

        for (uint8_t x = 0u; x < count; x++) {
            rgb_t c = base_colors[f];
            /* Resaltar el último LED encendido del piso recién actualizado */
            if ((f == updated_floor) && (x == (count - 1u))) {
                c = COLOR_HIGHLIGHT;
            }
            ledMatrixSetPixel(x, base_rows[f], c);
            ledMatrixSetPixel(x, (uint8_t)(base_rows[f] + 1u), c);
        }
    }

    (void)COLOR_OFF;
    ledMatrixShow();
}

void ledMatrixShow(void) {
    if (ftmDma_IsBusy()) {
        return;
    }
    encode_framebuffer_to_pwm();
    ftmDma_StartTransfer(s_dma_pwm_buf, WS2812_DMA_BUF_LEN);
}

bool ledMatrixIsBusy(void) {
    return ftmDma_IsBusy();
}