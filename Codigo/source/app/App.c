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
#include <string.h>

#include "app/display_intensity.h"
#include "app/id_input.h"
#include "app/pass_input.h"
#include "app/user.h"
#include "app/utils.h"
#include "app/app_types.h"

// FOR INIT
#include "hal/board.h"
#include "hal/card.h"
#include "hal/display.h"
#include "hal/leds.h"
#include "hal/system.h"
// #include "hal/timers.h"  /* Ya está incluido en app_types.h */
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

/*******************************************************************************
 * STATIC VARIABLES WITH FILE LEVEL SCOPE (TCBs, Stacks, g_app, Mutex y Semáforos)
 ******************************************************************************/
static OS_TCB   TaskInputsTCB;
static CPU_STK  TaskInputsStk[TASK_INPUTS_STK_SIZE];

static OS_TCB   TaskAccessTCB;
static CPU_STK  TaskAccessStk[TASK_ACCESS_STK_SIZE];

static OS_TCB   TaskDisplayTCB;
static CPU_STK  TaskDisplayStk[TASK_DISPLAY_STK_SIZE];

/* Estructura global compartida entre los 3 threads (como lo manejamos en el TP1) */
static app_t    g_app;

/* Objetos de sincronización y exclusión mutua del RTOS */
static OS_MUTEX AppDataMutex;           // Protege acceso concurrente a g_app
static OS_SEM   AccessWakeSem;          // Despierta Task_AccessCtrl ante nuevas entradas
static OS_SEM   DisplayWakeSem;         // Despierta Task_Display ante cambios visuales

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/
static void Task_Inputs(void *p_arg);
static void Task_AccessCtrl(void *p_arg);
static void Task_Display(void *p_arg);

static inline void App_LockData(OS_ERR *p_err);
static inline void App_UnlockData(OS_ERR *p_err);

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/
/* NOTIFICACIÓN DESDE INTERRUPCIONES (ISRs de Hardware) */
void App_NotifyInputFromISR(void) {
    OS_ERR err;
    /* Despierta a Task_Inputs usando su semáforo nativo (seguro desde ISR) */
    OSTaskSemPost(&TaskInputsTCB, OS_OPT_POST_NONE, &err);
}

uint32_t App_GetTicks(void) {
    OS_ERR err;
    return (uint32_t)OSTimeGet(&err);
}

/*******************************************************************************
 * PRIVATE FUNCTION DEFINITIONS
 ******************************************************************************/
static inline void App_LockData(OS_ERR *p_err) {
    OSMutexPend(&AppDataMutex, 0u, OS_OPT_PEND_BLOCKING, (CPU_TS *)0, p_err);
}

static inline void App_UnlockData(OS_ERR *p_err) {
    OSMutexPost(&AppDataMutex, OS_OPT_POST_NONE, p_err);
}

/* =========================================================================
 * THREAD 1: ADQUISICIÓN Y DECODIFICACIÓN DE ENTRADAS (Prioridad 4)
 * ========================================================================= */
static void Task_Inputs(void *p_arg) {
    OS_ERR err;
    CPU_TS ts;

    (void)p_arg;

    /* Arranca el timer SysTick del kernel al iniciar la tarea más prioritaria */
    OS_CPU_SysTickInitFreq(SystemCoreClock);

    while (DEF_ON) {
        /* 1. Duerme hasta que una ISR llame a App_NotifyInputFromISR()
         *    o venza la ventana de doble clic si hay un 1er clic pendiente */
        OS_TICK wait_ticks = (OS_TICK)wheelGetPendingTimeoutMs();
        OSTaskSemPend(wait_ticks, OS_OPT_PEND_BLOCKING, &ts, &err);

        if ((err == OS_ERR_NONE) || (err == OS_ERR_TIMEOUT)) {

            /* -------------------------------------------------------------
             * LECTOR DE TARJETA MAGNÉTICA
             * ------------------------------------------------------------- */
            if (cardAvailable()) {
                char     card_str[8];
                uint32_t id_num;

                /* Decodificación pesada (paridad + LRC) fuera del Mutex */
                processCardData();
                id_num = cardRead(card_str);

                /* Sección crítica ultracorta: volcar en g_app bajo Mutex */
                App_LockData(&err);
                if (id_num != 0u) {
                    g_app.card_id         = id_num;
                    g_app.card_read_error = false;
                } else {
                    /* calculateIdNumber() devuelve 0 si falló paridad/LRC o caracter inválido */
                    g_app.card_read_error = true;
                }
                g_app.new_card_flag = true;
                App_UnlockData(&err);

                /* Despertar a Task_AccessCtrl para procesar la tarjeta */
                OSSemPost(&AccessWakeSem, OS_OPT_POST_1, &err);
            }

            /* -------------------------------------------------------------
             * ENCODER ROTATIVO
             * ------------------------------------------------------------- */
            if (wheelAvailable()) {
                wheel_input_t evt = readWheel();

                if (evt != IDLE) {
                    App_LockData(&err);
                    g_app.wheel_evt      = evt;
                    g_app.new_wheel_flag = true;
                    App_UnlockData(&err);

                    /* Despertar a Task_AccessCtrl para procesar este gesto */
                    OSSemPost(&AccessWakeSem, OS_OPT_POST_1, &err);
                }

                /* Si todavía quedan más eventos en evtQueue, ceder 1 tick para que
                * Task_AccessCtrl (Prio 5) consuma el actual antes de sacar el siguiente */
                if (wheelAvailable()) {
                    OSTimeDly(1u, OS_OPT_TIME_DLY, &err);
                    if (TaskInputsTCB.SemCtr == 0u) {
                        OSTaskSemPost(&TaskInputsTCB, OS_OPT_POST_NONE, &err);
                    }
                }
            }
        }
    }
}

/* =========================================================================
 * THREAD 2: LÓGICA PRINCIPAL DE CONTROL DE ACCESO (Prioridad 5)
 * ========================================================================= */
static void Task_AccessCtrl(void *p_arg) {
    OS_ERR        err;
    CPU_TS        ts;

    /* Copias locales para trabajar fuera de la sección crítica del Mutex */
    app_state_t   local_state;
    bool          has_new_card;
    uint32_t      local_card_id;
    int8_t        local_delta;
    enc_btn_evt_t local_btn;

    (void)p_arg;

    while (DEF_ON) {
        /* Consultar estado actual bajo Mutex para decidir el timeout de espera */
        App_LockData(&err);
        local_state = g_app.state;
        App_UnlockData(&err);

        /* En reposo espera infinita (0u); ingresando PIN o puerta abierta 10000 ticks (10 s) */
        OS_TICK timeout = (local_state == APP_STATE_WAIT_CARD) ? 0u : 10000u;

        OSSemPend(&AccessWakeSem, timeout, OS_OPT_PEND_BLOCKING, &ts, &err);

        if (err == OS_ERR_NONE) {
            /* 1. Extraer y limpiar entradas pendientes de g_app bajo Mutex */
            App_LockData(&err);
            has_new_card         = g_app.new_card_flag;
            local_card_id        = g_app.card_id;
            local_delta          = g_app.encoder_delta;
            local_btn            = g_app.encoder_btn;

            g_app.new_card_flag  = false;
            g_app.encoder_delta  = 0;
            g_app.encoder_btn    = ENC_BTN_NONE;
            App_UnlockData(&err);

            /* 2. Ejecutar transición de la FSM (sin bloquear el Mutex mientras validas) */
            switch (local_state) {
                case APP_STATE_WAIT_CARD:
                    if (has_new_card) {
                        /* Ejemplo: pasar a ingreso de PIN */
                        App_LockData(&err);
                        g_app.state         = APP_STATE_ENTER_PIN;
                        g_app.pin_index     = 0u;
                        g_app.display_dirty = true;
                        App_UnlockData(&err);

                        OSSemPost(&DisplayWakeSem, OS_OPT_POST_1, &err);
                    }
                    break;

                case APP_STATE_ENTER_PIN:
                    /* Aquí procesarás local_delta y local_btn, actualizarás g_app bajo Mutex
                     * y postearás DisplayWakeSem cuando cambie la pantalla */
                    (void)local_card_id;
                    (void)local_delta;
                    (void)local_btn;
                    break;

                case APP_STATE_ACCESS_GRANTED:
                case APP_STATE_ACCESS_DENIED:
                case APP_STATE_ADMIN_MENU:
                default:
                    break;
            }
        } else if (err == OS_ERR_TIMEOUT) {
            /* Timeout de inactividad o cierre automático: volver a estado reposo */
            App_LockData(&err);
            g_app.state         = APP_STATE_WAIT_CARD;
            g_app.pin_index     = 0u;
            g_app.display_dirty = true;
            App_UnlockData(&err);

            OSSemPost(&DisplayWakeSem, OS_OPT_POST_1, &err);
        }
    }
}

/* =========================================================================
 * THREAD 3: VISUALIZACIÓN Y ANIMACIONES (Prioridad 6)
 * ========================================================================= */
static void Task_Display(void *p_arg) {
    OS_ERR      err;
    CPU_TS      ts;

    /* Copia local del snapshot visual */
    app_state_t vis_state;
    uint8_t     vis_pin_index;
    uint8_t     vis_floor;
    uint8_t     vis_brightness;
    bool        needs_full_redraw;

    (void)p_arg;

    while (DEF_ON) {
        /* Duerme hasta que Task_AccessCtrl postee DisplayWakeSem o pasen 100 ms (animaciones) */
        OSSemPend(&DisplayWakeSem, 100u, OS_OPT_PEND_BLOCKING, &ts, &err);

        /* Leer snapshot consistente de g_app bajo Mutex */
        App_LockData(&err);
        vis_state           = g_app.state;
        vis_pin_index       = g_app.pin_index;
        vis_floor           = g_app.granted_floor;
        vis_brightness      = g_app.brightness;
        needs_full_redraw   = g_app.display_dirty;
        g_app.display_dirty = false;
        App_UnlockData(&err);

        if (needs_full_redraw) {
            /* Redibujar estado completo según vis_state, vis_pin_index, vis_floor y vis_brightness */
            (void)vis_state;
            (void)vis_pin_index;
            (void)vis_floor;
            (void)vis_brightness;
        } else if (err == OS_ERR_TIMEOUT) {
            /* Avanzar frame de animación periódica (cada 100 ms) */
        }
    }
}

/* =========================================================================
 * INICIALIZACIÓN DE LA APLICACIÓN (Llamada desde main.c antes de OSStart)
 * ========================================================================= */
void App_Init(void) {
    OS_ERR err;

    /* 1. Inicializar estado global en valores por defecto */
    memset(&g_app, 0, sizeof(g_app));
    g_app.state         = APP_STATE_WAIT_CARD;
    g_app.brightness    = 50u;
    g_app.display_dirty = true;

    /* 2. Crear Mutex y Semáforos del kernel antes de lanzar las tareas */
    OSMutexCreate(&AppDataMutex, "App Data Mutex", &err);
    OSSemCreate(&AccessWakeSem, "Access Wake Sem", 0u, &err);
    OSSemCreate(&DisplayWakeSem, "Display Wake Sem", 1u, &err); // Arranca en 1 para dibujar estado inicial

    /* 3. Crear los 3 Threads (todos con q_size = 0u porque usamos g_app + Mutex) */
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

    OSTaskCreate(&TaskAccessTCB,
                 "Access Control Task",
                 Task_AccessCtrl,
                 (void *)0,
                 TASK_ACCESS_PRIO,
                 &TaskAccessStk[0],
                 TASK_ACCESS_STK_SIZE / 10u,
                 TASK_ACCESS_STK_SIZE,
                 0u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

    OSTaskCreate(&TaskDisplayTCB,
                 "Display Task",
                 Task_Display,
                 (void *)0,
                 TASK_DISPLAY_PRIO,
                 &TaskDisplayStk[0],
                 TASK_DISPLAY_STK_SIZE / 10u,
                 TASK_DISPLAY_STK_SIZE,
                 0u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

    
    
    cardInit(App_NotifyInputFromISR, App_GetTicks);

    wheelInit(App_NotifyInputFromISR, App_GetTicks);

    /* TODO: Inicializar los drivers (display) */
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
