#ifndef _WHEEL_H_
#define _WHEEL_H_

#include <stdbool.h>
#include <stdint.h>

/* =========================================================================
 * PARÁMETROS DE CALIBRACIÓN DEL ENCODER (Tiempos en ms / ticks del RTOS)
 * ========================================================================= */
#define WHEEL_DEBOUNCE_MS           20u     // Filtro anti-rebote mecánico del pulsador (RCHD)
#define WHEEL_CLICK_HOLD_MS         1000u   // Tiempo mínimo presionado para emitir CLICKHOLD
#define WHEEL_DOUBLE_CLICK_MS       250u    // Ventana máxima entre dos clics para DOUBLECLICK
#define WHEEL_STEPS_PER_DETENT      3       // Transiciones de cuadratura necesarias por paso

/* Tipos de eventos lógicos del encoder (misma que en el TP1) */
typedef enum {
    IDLE = 0u,
    RIGHTTURN,
    LEFTTURN,
    CLICK,
    DOUBLECLICK,
    CLICKHOLD
} wheel_input_t;

/* Callbacks inyectados desde App_Init() para mantener desacoplada la HAL */
typedef void     (*wheel_ready_cb_t)(void);
typedef uint32_t (*wheel_get_ticks_cb_t)(void);

/* Inicializa pines, interrupciones por ambos flancos y callbacks */
bool wheelInit(wheel_ready_cb_t on_input_cb, wheel_get_ticks_cb_t get_ticks_cb);

/* Devuelve true si hay al menos un evento listo para leer en la cola interna */
bool wheelAvailable(void);

/* Extrae y devuelve el siguiente evento lógico (o IDLE si no hay ninguno) */
wheel_input_t readWheel(void);

/* Devuelve los ms restantes si se está esperando un 2do clic (0 si no hay ventana activa) */
uint32_t wheelGetPendingTimeoutMs(void);

#endif // _WHEEL_H_