/***************************************************************************/ /**
   @file     App.c
   @brief    Application functions
   @author   Nicolás Magliola
  ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "MK64F12.h"
#include "system_MK64F12.h"
#include <os.h>
#include <stdbool.h>

#include "app/display_intensity.h"
#include "app/id_input.h"
#include "app/pass_input.h"
#include "app/user.h"
#include "app/utils.h"
#include "app/app_events.h"

// FOR INIT
#include "hal/board.h"
#include "hal/card.h"
#include "hal/display.h"
#include "hal/leds.h"
#include "hal/system.h"
#include "hal/timers.h"
#include "hal/wheel.h"
#include <stdbool.h>
#include <stdint.h>

// #define DEBUG

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/
#define TASK_INPUTS_PRIO        4u      // Alta: captura tarjeta y encoder sin perder pulsos
#define TASK_ACCESS_PRIO        5u      // Media: máquina de estados de control de acceso
#define TASK_DISPLAY_PRIO       6u      // Media-Baja: refresco visual y animaciones

#define TASK_INPUTS_STK_SIZE    256u    // 256 * 4 bytes = 1 KB
#define TASK_ACCESS_STK_SIZE    512u    // 512 * 4 bytes = 2 KB (maneja lógica y usuarios)
#define TASK_DISPLAY_STK_SIZE   256u    // 256 * 4 bytes = 1 KB

static OS_TCB   TaskInputsTCB;
static CPU_STK  TaskInputsStk[TASK_INPUTS_STK_SIZE];

static OS_TCB   TaskAccessTCB;
static CPU_STK  TaskAccessStk[TASK_ACCESS_STK_SIZE];

static OS_TCB   TaskDisplayTCB;
static CPU_STK  TaskDisplayStk[TASK_DISPLAY_STK_SIZE];

typedef enum {
    STATE_WAIT_CARD = 0u,   // Sistema en reposo esperando tarjeta magnética
    STATE_ENTER_PIN,        // Tarjeta válida leída; usuario ingresando PIN con encoder
    STATE_DOOR_OPEN,        // Acceso concedido; puerta abierta por unos segundos
    STATE_ACCESS_DENIED     // Error de PIN o tarjeta no registrada
} access_state_t;





/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

 /* Prototipos de los 3 Threads */
static void Task_Inputs(void *p_arg);
static void Task_AccessCtrl(void *p_arg);
static void Task_Display(void *p_arg);

/* Función segura para ser llamada desde las ISRs de tarjeta y encoder */
void App_NotifyInputFromISR(void);

/*******************************************************************************
 *******************************************************************************
 GLOBAL FUNCTION DEFINITIONS
 *******************************************************************************
 ******************************************************************************/
// NOTIFICACIÓN DESDE INTERRUPCIONES (ISRs de Hardware)
void App_NotifyInputFromISR(void) {
    OS_ERR err;
    /* Despierta a Task_Inputs usando su semáforo nativo (0 bytes extra en RAM) */
    OSTaskSemPost(&TaskInputsTCB, OS_OPT_POST_NONE, &err);
  }


/* =========================================================================
 * THREAD 1: ADQUISICIÓN Y DECODIFICACIÓN DE ENTRADAS (Prioridad 4)
 * ========================================================================= */
static void Task_Inputs(void *p_arg) {
    OS_ERR    err;
    CPU_TS    ts;
    app_msg_t out_msg;

    (void)p_arg;

    /* Arranca el timer SysTick del kernel al iniciar la tarea más prioritaria */
    OS_CPU_SysTickInitFreq(SystemCoreClock);

    while (DEF_ON) {
        /* 1. Duerme (0% CPU) hasta que una ISR llame a App_NotifyInputFromISR() */
        OSTaskSemPend(0u, OS_OPT_PEND_BLOCKING, &ts, &err);

        if (err == OS_ERR_NONE) {
            /* 2. Aquí consultaremos a los drivers (card.c y wheel.c):
             *
             *    - Si card.c completó lectura:
             *      out_msg.field.type  = EVT_CARD_SWIPED;
             *      out_msg.field.value = id_leido;
             *      OSTaskQPost(&TaskAccessTCB, out_msg.as_ptr, sizeof(void *), OS_OPT_POST_FIFO, &err);
             *
             *    - Si wheel.c detectó giro o clic:
             *      out_msg.field.type  = EVT_ENC_ROTATE;
             *      out_msg.field.value = paso; // +1 o -1
             *      OSTaskQPost(&TaskAccessTCB, out_msg.as_ptr, sizeof(void *), OS_OPT_POST_FIFO, &err);
             */
            (void)out_msg;
        }
    }
}

/* =========================================================================
 * THREAD 2: LÓGICA PRINCIPAL DE CONTROL DE ACCESO (Prioridad 5)
 * ========================================================================= */
static void Task_AccessCtrl(void *p_arg) {
    OS_ERR         err;
    OS_MSG_SIZE    msg_size;
    CPU_TS         ts;
    app_msg_t      rx_msg;
    app_msg_t      vis_msg;

    /* Variables de estado locales del thread (nadie más las toca) */
    access_state_t current_state = STATE_WAIT_CARD;
    uint32_t       active_card_id = 0u;
    uint8_t        pin_digits[4]  = {0u};
    uint8_t        digit_index    = 0u;

    (void)p_arg;

    /* Ordenar pantalla inicial en reposo */
    vis_msg.field.type  = VIS_CMD_IDLE;
    vis_msg.field.value = 0;
    OSTaskQPost(&TaskDisplayTCB, vis_msg.as_ptr, sizeof(void *), OS_OPT_POST_FIFO, &err);

    while (DEF_ON) {
        /* Timeout dinámico:
         * - En reposo (WAIT_CARD): espera infinita (0u)
         * - Ingresando PIN o puerta abierta: timeout de 10000 ms (10 seg) */
        OS_TICK timeout = (current_state == STATE_WAIT_CARD) ? 0u : 10000u;

        rx_msg.as_ptr = OSTaskQPend(timeout,
                                    OS_OPT_PEND_BLOCKING,
                                    &msg_size,
                                    &ts,
                                    &err);

        if (err == OS_ERR_NONE) {
            /* Procesar evento recibido desde Task_Inputs según el estado actual */
            switch (current_state) {
                case STATE_WAIT_CARD:
                    if (rx_msg.field.type == EVT_CARD_SWIPED) {
                        active_card_id = (uint32_t)rx_msg.field.value;
                        digit_index    = 0u;
                        current_state  = STATE_ENTER_PIN;

                        vis_msg.field.type  = VIS_CMD_ENTER_PIN;
                        vis_msg.field.value = 0;
                        OSTaskQPost(&TaskDisplayTCB, vis_msg.as_ptr, sizeof(void *), OS_OPT_POST_FIFO, &err);
                    }
                    break;

                case STATE_ENTER_PIN:
                    /* Aquí irá la lógica con EVT_ENC_ROTATE, EVT_ENC_BTN_SHORT y EVT_ENC_BTN_LONG */
                    (void)active_card_id;
                    (void)pin_digits;
                    (void)digit_index;
                    break;

                case STATE_DOOR_OPEN:
                case STATE_ACCESS_DENIED:
                default:
                    break;
            }
        } else if (err == OS_ERR_TIMEOUT) {
            /* Venció el tiempo de espera (inactividad o cierre automático de puerta) */
            current_state = STATE_WAIT_CARD;
            vis_msg.field.type  = VIS_CMD_IDLE;
            vis_msg.field.value = 0;
            OSTaskQPost(&TaskDisplayTCB, vis_msg.as_ptr, sizeof(void *), OS_OPT_POST_FIFO, &err);
        }
    }
}

/* =========================================================================
 * THREAD 3: VISUALIZACIÓN Y ANIMACIONES (Prioridad 6)
 * ========================================================================= */
static void Task_Display(void *p_arg) {
    OS_ERR      err;
    OS_MSG_SIZE msg_size;
    CPU_TS      ts;
    app_msg_t   cmd_msg;

    uint8_t     current_mode = VIS_CMD_IDLE;

    (void)p_arg;

    while (DEF_ON) {
        /* Espera órdenes visuales con timeout de 100 ms para refrescar animaciones */
        cmd_msg.as_ptr = OSTaskQPend(100u,
                                     OS_OPT_PEND_BLOCKING,
                                     &msg_size,
                                     &ts,
                                     &err);

        if (err == OS_ERR_NONE) {
            current_mode = cmd_msg.field.type;
            /* Actualizar estado visual inmediato según cmd_msg.field.type y cmd_msg.field.value */
        } else if (err == OS_ERR_TIMEOUT) {
            /* Ejecutar siguiente frame de animación según current_mode (si aplica) */
            (void)current_mode;
        }
    }
}





void App_Init(void) {

	OS_ERR err;

    /* Thread de Entradas: no necesita cola propia (q_size = 0), usa su semáforo nativo */
    OSTaskCreate(&TaskInputsTCB,
                 "Inputs Task",
                 Task_Inputs,
                 (void *)0,
                 TASK_INPUTS_PRIO,
                 &TaskInputsStk[0],
                 TASK_INPUTS_STK_SIZE / 10u,
                 TASK_INPUTS_STK_SIZE,
                 0u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

    /* Thread de Control de Acceso: cola nativa de 10 mensajes */
    OSTaskCreate(&TaskAccessTCB,
                 "Access Control Task",
                 Task_AccessCtrl,
                 (void *)0,
                 TASK_ACCESS_PRIO,
                 &TaskAccessStk[0],
                 TASK_ACCESS_STK_SIZE / 10u,
                 TASK_ACCESS_STK_SIZE,
                 10u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

    /* Thread de Visualización: cola nativa de 8 mensajes */
    OSTaskCreate(&TaskDisplayTCB,
                 "Display Task",
                 Task_Display,
                 (void *)0,
                 TASK_DISPLAY_PRIO,
                 &TaskDisplayStk[0],
                 TASK_DISPLAY_STK_SIZE / 10u,
                 TASK_DISPLAY_STK_SIZE,
                 8u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

	// TODO: Inicializar los drivers -> Voy a necesitar usar
	// callbacks para poder utilizar parámetros del RTOS en la
	// definición de las interrupciones (PORT_HANDLERS) utilizadas


}


/*void resetState(app_t* app) {
  app->state = INITIAL;
  app->firstRun = true;
  app->passVerified = false;
  app->idxDataset = 0;
  app->openLockTimer.started = false;
  app->changePassTimer.started = false;
  app->invalidIdTimer.started = false;
  app->badPassTimer.started = false;
}*/
/*******************************************************************************
 *******************************************************************************
                        LOCAL FUNCTION DEFINITIONS
 *******************************************************************************
 ******************************************************************************/

/*******************************************************************************
 ******************************************************************************/
