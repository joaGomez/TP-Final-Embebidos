#ifndef APP_TYPES_H_
#define APP_TYPES_H_

#include <stdint.h>
#include <stdbool.h>
#include "hal/wheel.h"
#include "app/user.h"

/* =========================================================================
 * 1. ESTADOS DE LA MÁQUINA DE CONTROL DE ACCESO
 * ========================================================================= */
typedef enum {
    APP_STATE_INITIAL = 0u,     // Reposo: espera tarjeta o clic del encoder
    APP_STATE_INPUT_ID,         // Ingreso manual de ID de 8 dígitos
    APP_STATE_INPUT_PASS,       // Ingreso de PIN (4 o 5 dígitos)
    APP_STATE_DOOR_OPEN,        // Acceso concedido: pestillo activo 5s (DC cambia clave)
    APP_STATE_CHANGE_PASS,      // Ingreso de nueva clave tras DOUBLECLICK
    APP_STATE_DISPLAY_INTENSITY,// Ajuste de brillo del display de 7 segmentos
    APP_STATE_SHOW_MSG          // Cartel temporal (INVALID ID, BAD PASS, BLOCKED, etc.)
} app_state_t;

/* =========================================================================
 * 2. MENSAJES DE VISUALIZACIÓN (Task_AccessCtrl -> Task_Display)
    
    La consigna pide "El thread principal deberá comunicarse con el de
    visualización usando Message Queue u otro mecanismo de sincronización." 

 * ========================================================================= */
typedef enum {
    DISP_MSG_INIT = 0u,         // Dibujo inicial de la matriz LED (todos los pisos en 0)
    DISP_MSG_FLOOR_UPDATE,      // Incremento de personas en un piso tras acceso exitoso
    DISP_MSG_ACCESS_DENIED,     // Alerta visual breve en matriz LED (opcional)
    DISP_MSG_RESET_COUNTS       // Reinicio de contadores (modo admin)
} display_msg_type_t;

typedef struct {
    display_msg_type_t type;
    uint8_t            updated_floor;           // Piso que acaba de recibir un ingreso
    uint8_t            floor_counts[NUM_FLOORS];// Copia actualizada de contadores por piso
} display_msg_t;

/* =========================================================================
 * 3. ESTRUCTURA GLOBAL COMPARTIDA ENTRE Task_Inputs Y Task_AccessCtrl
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
    uint8_t         granted_floor;      // Último piso habilitado
    uint8_t         floor_counts[NUM_FLOORS]; // Personas registradas por piso
} app_t;

#endif /* APP_TYPES_H_ */