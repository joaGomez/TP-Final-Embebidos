#ifndef APP_TYPES_H_
#define APP_TYPES_H_

#include <stdint.h>
#include <stdbool.h>
#include "hal/wheel.h"

/* =========================================================================
 * 1. ESTADOS DE LA MÁQUINA PRINCIPAL
 * ========================================================================= */
typedef enum {
    APP_STATE_WAIT_CARD = 0u,   // Reposo esperando tarjeta (o ingreso manual / brillo)
    APP_STATE_ENTER_PIN,        // Tarjeta leída, ingresando PIN con encoder
    APP_STATE_ACCESS_GRANTED,   // Validación OK -> puerta abierta / piso asignado
    APP_STATE_ACCESS_DENIED,    // Error de ID o PIN
    APP_STATE_ADMIN_MENU        // Modo configuración / cambio de PIN / brillo
} app_state_t;

/* =========================================================================
 * 2. ESTRUCTURA GLOBAL COMPARTIDA (app_t)
 *    Siempre leer/escribir encerrada entre App_LockData() y App_UnlockData()
 * ========================================================================= */
typedef struct {
    /* --- Sección actualizada por Task_Inputs --- */
    bool            new_card_flag;      // true cuando hay un ID nuevo sin procesar
    uint32_t        card_id;            // Último ID leído de la tarjeta
    bool            card_read_error;    // true si falló paridad/LRC

    bool            new_wheel_flag;     // true cuando hay un gesto nuevo del encoder
    wheel_input_t   wheel_evt;          // RIGHTTURN, LEFTTURN, CLICK, DOUBLECLICK, CLICKHOLD

    /* --- Sección actualizada por Task_AccessCtrl --- */
    app_state_t     state;              // Estado actual del sistema
    uint8_t         pin_digits[5];      // Dígitos ingresados (hasta 5 si soporta fullPass)
    uint8_t         pin_index;          // Cantidad de dígitos confirmados
    uint8_t         granted_floor;      // Piso habilitado al conceder acceso
    uint8_t         brightness;         // Brillo actual (0..100%)

    /* --- Flag de refresco para Task_Display --- */
    bool            display_dirty;      // true cuando cambió algo que debe dibujarse
} app_t;

#endif /* APP_TYPES_H_ */