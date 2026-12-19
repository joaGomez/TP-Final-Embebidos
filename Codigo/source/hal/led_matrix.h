#ifndef LED_MATRIX_H_
#define LED_MATRIX_H_

#include <stdint.h>
#include <stdbool.h>
#include "app/user.h"   // Para NUM_FLOORS, FLOOR_1, FLOOR_2, FLOOR_3

#define MATRIX_ROWS     8u
#define MATRIX_COLS     8u
#define MATRIX_LEDS     (MATRIX_ROWS * MATRIX_COLS)

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb_t;

/**
 * @brief Inicializa el periférico FTM + eDMA y limpia el buffer. El primer envío corresponde a DISP_MSG_INIT.
 * @return true si se inicializó correctamente, false en caso de error.
 */
bool ledMatrixInit(void);

/**
 * @brief Apaga todos los LEDs en el buffer local.
 */
void ledMatrixClear(void);

/**
 * @brief Establece el color de un píxel (x, y) por filas de izquierda a derecha, con y=0 en la base.
 */
void ledMatrixSetPixel(uint8_t x, uint8_t y, rgb_t color);

/**
 * @brief Actualiza la visualización de los 3 pisos según los contadores recibidos
 *        desde Task_AccessCtrl y dispara la transferencia DMA.
 *
 * @param floor_counts  Arreglo de tamaño NUM_FLOORS con personas por piso.
 */
void ledMatrixUpdateFloors(const uint8_t floor_counts[NUM_FLOORS]);

/* Omite solo la fila superior del último ingreso al piso indicado. */
void ledMatrixShowFirstRow(const uint8_t floor_counts[NUM_FLOORS], uint8_t enteringFloor);

/**
 * @brief Convierte el framebuffer RGB a duty-cycles PWM y lanza el eDMA.
 *        No bloquea si hay una transferencia en curso.
 */
void ledMatrixShow(void);

/**
 * @brief Indica si el DMA sigue transmitiendo el frame actual.
 */
bool ledMatrixIsBusy(void);

#endif /* LED_MATRIX_H_ */
