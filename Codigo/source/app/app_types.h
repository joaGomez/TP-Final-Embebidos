#ifndef APP_TYPES_H_
#define APP_TYPES_H_

#include <stdint.h>
#include <stdbool.h>

/* =========================================================================
 * 1. ESTADOS DE LA MÁQUINA PRINCIPAL (Igual estilo que el TP1)
 * ========================================================================= */
typedef enum {
    APP_STATE_WAIT_CARD = 0u,   // Reposo esperando tarjeta
    APP_STATE_ENTER_PIN,        // Tarjeta leída, ingresando PIN con encoder
    APP_STATE_ACCESS_GRANTED,   // Validación OK -> puerta abierta / piso asignado
    APP_STATE_ACCESS_DENIED,    // Error de ID o PIN
    APP_STATE_ADMIN_MENU        // Opcional: modo configuración / brillo
} app_state_t;

/* =========================================================================
 * 2. EVENTOS DE ENTRADA Y TIPOS DE PULSACIÓN
 * ========================================================================= */
typedef enum {
    ENC_BTN_NONE = 0u,
    ENC_BTN_SHORT,              // Confirmar dígito / Enter
    ENC_BTN_LONG                // Borrar / Cancelar
} enc_btn_evt_t;

/* =========================================================================
 * 3. ESTRUCTURA GLOBAL COMPARTIDA (app_t)
 *    Siempre leer/escribir encerrada entre OSMutexPend() y OSMutexPost()
 * ========================================================================= */
typedef struct {
    /* --- Sección actualizada por Task_Inputs --- */
    bool            new_card_flag;      // true cuando hay un ID nuevo sin procesar
    uint32_t        card_id;            // Último ID leído de la tarjeta
    bool            card_read_error;    // true si falló paridad/LRC

    int8_t          encoder_delta;      // Pasos acumulados (+1, -1, etc.)
    enc_btn_evt_t   encoder_btn;        // Último evento del pulsador

    /* --- Sección actualizada por Task_AccessCtrl --- */
    app_state_t     state;              // Estado actual del sistema
    uint8_t         pin_digits[4];      // Dígitos ingresados
    uint8_t         pin_index;          // Cantidad de dígitos confirmados (0..4)
    uint8_t         granted_floor;      // Piso habilitado al conceder acceso
    uint8_t         brightness;         // Brillo actual (0..100%)

    /* --- Flag de refresco para Task_Display --- */
    bool            display_dirty;      // true cuando cambió algo que debe dibujarse
} app_t;

#endif /* APP_TYPES_H_ */