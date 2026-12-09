#ifndef APP_EVENTS_H_
#define APP_EVENTS_H_

#include <stdint.h>

/* =========================================================================
 * 1. EVENTOS DE ENTRADA (Task_Inputs -> Task_AccessCtrl)
 * ========================================================================= */
typedef enum {
    EVT_NONE = 0u,
    EVT_CARD_SWIPED,        // value: ID numérico de la tarjeta (hasta 24 bits)
    EVT_CARD_READ_ERROR,    // value: 0 (error de paridad, LRC o trama incompleta)
    EVT_ENC_ROTATE,         // value: +1 (giro horario) o -1 (giro antihorario)
    EVT_ENC_BTN_SHORT,      // value: 0 (pulsación corta -> confirmar / Enter)
    EVT_ENC_BTN_LONG        // value: 0 (pulsación larga -> borrar / cancelar)
} input_evt_type_t;

/* =========================================================================
 * 2. COMANDOS VISUALES (Task_AccessCtrl -> Task_Display)
 * ========================================================================= */
typedef enum {
    VIS_CMD_IDLE = 0u,      // value: 0 (pantalla en reposo esperando tarjeta)
    VIS_CMD_ENTER_PIN,      // value: cantidad de dígitos ingresados (0 a 4) o dígito actual
    VIS_CMD_ACCESS_GRANTED, // value: número de piso autorizado (ej. 1, 2, 3)
    VIS_CMD_ACCESS_DENIED,  // value: 0 (animación de acceso denegado)
    VIS_CMD_SET_BRIGHTNESS  // value: nivel de brillo (0 a 100%)
} vis_cmd_type_t;

/* =========================================================================
 * 3. ESTRUCTURA DE MENSAJE COMPACTO DE 32 BITS (Cero RAM dinámica)
 * ========================================================================= */
typedef union {
    void *as_ptr;               // Se pasa directo a OSTaskQPost / OSTaskQPend
    struct {
        uint8_t  type;          // Tipo de evento o comando (8 bits)
        int32_t  value : 24;    // Dato asociado con signo (24 bits: -8.388.608 a +8.388.607)
    } field;
} app_msg_t;

#endif /* APP_EVENTS_H_ */