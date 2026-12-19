#ifndef _WHEEL_H_
#define _WHEEL_H_

#include <stdbool.h>
#include <stdint.h>

/* =========================================================================
 * PARÁMETROS DE CALIBRACIÓN DEL ENCODER (Tiempos en ms / ticks del RTOS)
 * ========================================================================= */
#define WHEEL_DEBOUNCE_MS           20u     // Filtro anti-rebote mecánico del pulsador (RCHD)
#define WHEEL_CLICK_HOLD_MS         1000u   // Tiempo mínimo presionado para emitir CLICKHOLD
#define WHEEL_DOUBLE_CLICK_MS       350u    // Desde soltar hasta iniciar la segunda presión
#define WHEEL_STEPS_PER_DETENT      4       // Transiciones de cuadratura necesarias por paso

/* Tipos de eventos lógicos del encoder (misma que en el TP1) */
typedef enum {
    IDLE = 0u,
    RIGHTTURN,
    LEFTTURN,
    CLICK,
    DOUBLECLICK,
    CLICKHOLD
} wheel_input_t;

typedef void (*wheel_ready_cb_t)(void);

bool wheelInit(wheel_ready_cb_t callback);
// Temporizadores del pulsador desde el hook de 1 ms de Micrium.
void wheelTick(void);
wheel_input_t readWheel(void);

#endif // _WHEEL_H_
