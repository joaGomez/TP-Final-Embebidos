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
#include "app/utils.h"
#include "app/app_types.h"
#include "app/occupancy.h"

// FOR INIT
#include "hal/board.h"
#include "hal/card.h"
#include "hal/display.h"
#include "hal/leds.h"
#include "hal/led_matrix.h"
#include "hal/system.h"
#include "hal/wheel.h"


// #define DEBUG

/* TODO LIST 

TODO: Debe haber al menos 9 tarjetas pregrabadas:
● Tarjetas 1, 2 y 3: Usuarios del piso 1.
● Tarjetas 4, 5 y 6: Usuarios del piso 2.
● Tarjetas 7, 8 y 9: Usuarios del piso 3.

TODO: Inicializar los drivers que si fallan salen o prenden un LED



*/



/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 *****************
 *****************
 ******************************************************************************/
#define TASK_INPUTS_PRIO        4u      // Alta: captura tarjeta y encoder sin perder pulsos
#define TASK_ACCESS_PRIO        5u      // Media: máquina de estados de control de acceso
#define TASK_DISPLAY_PRIO       6u      // Media-Baja: refresco visual y animaciones

#define TASK_INPUTS_STK_SIZE    256u    // 256 * 4 bytes = 1 KB
#define TASK_ACCESS_STK_SIZE    512u    // 512 * 4 bytes = 2 KB (maneja lógica y usuarios)
#define TASK_DISPLAY_STK_SIZE   256u    // 256 * 4 bytes = 1 KB

#define DISPLAY_Q_SIZE          8u      // Capacidad de la cola de mensajes hacia Task_Display

/* Tiempos de control de acceso (en ticks = ms) */
#define TIMEOUT_INACTIVITY_MS   15000u  // 15 s de inactividad -> vuelve a reposo
#define TIMEOUT_DOOR_OPEN_MS    5000u   // 5 s pestillo abierto (consigna)
#define TIMEOUT_MSG_MS          3000u   // 3 s carteles de error / confirmación
#define MAX_FAILED_ATTEMPTS     3u      // Bloqueo de ID tras 3 intentos fallidos

/*******************************************************************************
 * STATIC VARIABLES WITH FILE LEVEL SCOPE (TCBs, Stacks, g_app, Mutex y Semáforos)
 ******************************************************************************/
static OS_TCB        TaskInputsTCB;
static CPU_STK       TaskInputsStk[TASK_INPUTS_STK_SIZE];

static OS_TCB        TaskAccessTCB;
static CPU_STK       TaskAccessStk[TASK_ACCESS_STK_SIZE];

static OS_TCB        TaskDisplayTCB;
static CPU_STK       TaskDisplayStk[TASK_DISPLAY_STK_SIZE];

/* Estructura global compartida entre Task_Inputs y Task_AccessCtrl */
static app_t         g_app;

/* Objetos de sincronización del RTOS */
static OS_MUTEX      AppDataMutex;      // Protege g_app entre Task_Inputs y Task_AccessCtrl
static OS_SEM        AccessWakeSem;     // Despierta Task_AccessCtrl ante eventos de entrada
static OS_Q          DisplayQueue;      // Message Queue: Task_AccessCtrl -> Task_Display

/* En Expressions, matrixDiag distingue el acceso de la transmisión física.
 * DMA terminado no implica que los WS2812B hayan recibido la trama. */
static volatile struct {
    uint32_t queued, received, completed, timeouts;
    OS_ERR queueError, waitError;
    uint8_t counts[NUM_FLOORS];
    uint32_t dmaError, remaining;
} matrixDiag;

static OS_SEM        DmaDoneSem;        // Sincroniza Task_Display con fin de DMA0


/* Pool estático circular para los mensajes enviados por DisplayQueue */
static display_msg_t DisplayMsgPool[DISPLAY_Q_SIZE];
static uint8_t       DisplayMsgPoolIdx = 0u;

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/
static void Task_Inputs(void *p_arg);
static void Task_AccessCtrl(void *p_arg);
static void Task_Display(void *p_arg);

static inline void App_LockData(OS_ERR *p_err);
static inline void App_UnlockData(OS_ERR *p_err);

static void App_DmaDoneFromISR(void);
static void App_SendDisplayMsg(display_msg_type_t type, uint8_t floor, const uint8_t *counts);
static void App_EnterInitialState(char *id_buf, char *pass_buf, bool *full_pass, int8_t *idx_dataset);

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

static void App_DmaDoneFromISR(void) {
    OS_ERR err;
    OSIntEnter();
    matrixDiag.completed++;
    OSSemPost(&DmaDoneSem, OS_OPT_POST_1, &err);
    OSIntExit();
}

/* Publica un mensaje en la Message Queue hacia Task_Display sin bloquearse */
static void App_SendDisplayMsg(display_msg_type_t type, uint8_t floor, const uint8_t *counts) {
    OS_ERR err;
    display_msg_t *msg = &DisplayMsgPool[DisplayMsgPoolIdx];
    DisplayMsgPoolIdx = (uint8_t)((DisplayMsgPoolIdx + 1u) % DISPLAY_Q_SIZE);

    msg->type = type;
    msg->entering_floor = floor;
    if (counts != NULL) {
        memcpy(msg->floor_counts, counts, NUM_FLOORS);
    } else {
        memset(msg->floor_counts, 0, NUM_FLOORS);
    }

    OSQPost(&DisplayQueue,
            (void *)msg,
            (OS_MSG_SIZE)sizeof(display_msg_t),
            OS_OPT_POST_FIFO,
            &err);
    matrixDiag.queueError = err;
    if (err == OS_ERR_NONE) matrixDiag.queued++;
}

/* Restaura el estado de reposo y el cartel inicial en el display de 7 segmentos */
static void App_EnterInitialState(char *id_buf, char *pass_buf, bool *full_pass, int8_t *idx_dataset) {
    OS_ERR err;

    memset(id_buf, 0, ID_LEN);
    memset(pass_buf, 0, PASS_LEN);
    *full_pass   = false;
    *idx_dataset = 0;

    ledOff(RED);
    ledOff(GREEN);
    ledOn(BLUE);

    writeString("CLICK TO LOG IN - DOUBLE CLICK FOR INTENSITY");

    App_LockData(&err);
    g_app.state = APP_STATE_INITIAL;
    App_UnlockData(&err);
}

static void App_NotifyWheelFromISR(void) {
    OS_ERR err;
    OSSemPost(&AccessWakeSem, OS_OPT_POST_1, &err);
}

_Static_assert(OS_CFG_TICK_RATE_HZ == 1000u, "El encoder requiere ticks de 1 ms");
static void App_TimeTickHook(void) {
    wheelTick();
    displayTick();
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
        OSTaskSemPend(0u, OS_OPT_PEND_BLOCKING, &ts, &err);
        if (err == OS_ERR_NONE) {
            /* -------------------------------------------------------------
             * LECTOR DE TARJETA MAGNÉTICA
             * ------------------------------------------------------------- */
            if (cardAvailable()) {
                char     card_str[ID_LEN];
                uint32_t id_num;

                /* Decodificación pesada (paridad + LRC) fuera del Mutex */
                processCardData();
                id_num = cardRead(card_str);

                /* Sección crítica ultracorta: volcar en g_app bajo Mutex */
                App_LockData(&err);
                if (id_num != 0u) {
                    memcpy(g_app.card_id, card_str, ID_LEN);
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

        }
    }
}

/* =========================================================================
 * THREAD 2: LÓGICA PRINCIPAL DE CONTROL DE ACCESO (Prioridad 5)
 * ========================================================================= */
static void Task_AccessCtrl(void *p_arg) {
    OS_ERR        err;
    CPU_TS        ts;

    /* Variables locales de la FSM (análogas al struct app del TP1) */
    app_state_t   state = APP_STATE_INITIAL;
    char          id[ID_LEN]     = {0};
    char          pass[PASS_LEN] = {0};
    bool          fullPass       = false;
    int8_t        idxDataset     = 0;

    /* Seguridad: intentos fallidos consecutivos y bloqueo por usuario */
    uint8_t       failedAttempts[MAX_USERS] = {0};
    bool          userBlocked[MAX_USERS]    = {false};

    /* Copias locales de entradas extraídas bajo Mutex */
    bool          has_new_card;
    bool          local_card_err;
    wheel_input_t local_wheel_evt;

    (void)p_arg;

    /* OSQPost requiere que el kernel ya esté en ejecución. */
    App_SendDisplayMsg(DISP_MSG_INIT, NUM_FLOORS, NULL);
    /* Inicializar estado visual de arranque */
    App_EnterInitialState(id, pass, &fullPass, &idxDataset);

    while (DEF_ON) {
        /* 1. Determinar timeout dinámico según el estado actual */
        OS_TICK timeout;
        switch (state) {
            case APP_STATE_INITIAL:
                timeout = 0u;                       // Reposo absoluto (0% CPU)
                break;
            case APP_STATE_DOOR_OPEN:
                timeout = TIMEOUT_DOOR_OPEN_MS;     // 5 s pestillo abierto
                break;
            case APP_STATE_SHOW_MSG:
                timeout = TIMEOUT_MSG_MS;           // 3 s cartel informativo/error
                break;
            case APP_STATE_INPUT_ID:
            case APP_STATE_INPUT_PASS:
            case APP_STATE_CHANGE_PASS:
            case APP_STATE_DISPLAY_INTENSITY:
            default:
                timeout = TIMEOUT_INACTIVITY_MS;    // 15 s por inactividad
                break;
        }

        /* 2. Dormir hasta recibir tarjeta o gesto del encoder o vencer timeout */
        OSSemPend(&AccessWakeSem, timeout, OS_OPT_PEND_BLOCKING, &ts, &err);

        /* 3. Caso Timeout: cerrar puerta, terminar mensaje o cancelar por inactividad */
        if (err == OS_ERR_TIMEOUT) {
            state = APP_STATE_INITIAL;
            App_EnterInitialState(id, pass, &fullPass, &idxDataset);
            continue;
        }

        if (err != OS_ERR_NONE) {
            continue;
        }

        /* 4. Extraer y limpiar eventos pendientes de g_app bajo Mutex */
        App_LockData(&err);
        has_new_card         = g_app.new_card_flag;
        local_card_err       = g_app.card_read_error;
        if (has_new_card && !local_card_err &&
            (state == APP_STATE_INITIAL || state == APP_STATE_INPUT_ID)) {
            memcpy(id, g_app.card_id, ID_LEN);
        }
        g_app.new_card_flag  = false;

        App_UnlockData(&err);

        /* 5. Atajo de Tarjeta Magnética (válido en INITIAL o mientras escribe ID) */
        if (has_new_card && ((state == APP_STATE_INITIAL) || (state == APP_STATE_INPUT_ID))) {
            ledOff(BLUE);
            if (local_card_err) {
                ledOn(RED);
                writeString("CARD ERROR");
                state = APP_STATE_SHOW_MSG;
            } else {
                if (searchId(id, &idxDataset)) {
                    if (userBlocked[idxDataset]) {
                        ledOn(RED);
                        writeString("ID BLOCKED");
                        state = APP_STATE_SHOW_MSG;
                    } else {
                        state = APP_STATE_INPUT_PASS;
                        initPassInput();
                    }
                } else {
                    ledOn(RED);
                    writeString("INVALID ID");
                    state = APP_STATE_SHOW_MSG;
                }
            }

            App_LockData(&err);
            g_app.state = state;
            App_UnlockData(&err);
            continue;
        }

        /* 6. Procesamiento de gestos del Encoder según el estado de la FSM */
        local_wheel_evt = readWheel();
        if (local_wheel_evt == IDLE) {
            continue;
        }

        switch (state) {
            case APP_STATE_INITIAL:
                if (local_wheel_evt == CLICK) {
                    ledOff(BLUE);
                    state = APP_STATE_INPUT_ID;
                    initIdInput();
                } else if (local_wheel_evt == DOUBLECLICK) {
                    ledOff(BLUE);
                    state = APP_STATE_DISPLAY_INTENSITY;
                    cleanDisplay();
                    writeString("0000");
                }
                break;

            case APP_STATE_INPUT_ID: {
                IdInputState idSt = handleIdInput(id, local_wheel_evt);
                if (idSt == ID_CANCELLED) {
                    state = APP_STATE_INITIAL;
                    App_EnterInitialState(id, pass, &fullPass, &idxDataset);
                } else if (idSt == ID_CONFIRMED) {
                    if (searchId(id, &idxDataset)) {
                        if (userBlocked[idxDataset]) {
                            ledOn(RED);
                            writeString("ID BLOCKED");
                            state = APP_STATE_SHOW_MSG;
                        } else {
                            state = APP_STATE_INPUT_PASS;
                            initPassInput();
                        }
                    } else {
                        ledOn(RED);
                        writeString("INVALID ID");
                        state = APP_STATE_SHOW_MSG;
                    }
                }
                break;
            }

            case APP_STATE_INPUT_PASS: {
                PassInputState passSt = handlePassInput(pass, local_wheel_evt, &fullPass);
                if (passSt == PASS_CANCELLED) {
                    state = APP_STATE_INITIAL;
                    App_EnterInitialState(id, pass, &fullPass, &idxDataset);
                } else if (passSt == PASS_CONFIRMED) {
                    if (checkPass(&idxDataset, pass, fullPass)) {
                        uint8_t floor = userDataset[idxDataset].floor;
                        uint8_t counts_snapshot[NUM_FLOORS];

                        if (floor >= NUM_FLOORS) {
                            floor = FLOOR_1;
                        }

                        /* Limpiar intentos fallidos */
                        failedAttempts[idxDataset] = 0u;

                        /* Actualizar presencia y contador en la misma sección crítica. */
                        App_LockData(&err);
                        floor_event_t event = toggleOccupancy(&g_app.inside[idxDataset],
                                                               &g_app.floor_counts[floor]);
                        if (event != FLOOR_FULL) {
                            g_app.granted_floor = floor;
                            memcpy(counts_snapshot, g_app.floor_counts, NUM_FLOORS);
                        }
                        App_UnlockData(&err);

                        if (event == FLOOR_FULL) {
                            ledOn(RED);
                            writeString("PISO LLENO"); 
                            state = APP_STATE_SHOW_MSG;
                        } else {
                            ledOn(GREEN);
                            writeString("DC TO CHANGE PASS");

                            /* Notificar inmediatamente a Task_Display vía Message Queue */
                            App_SendDisplayMsg(event == FLOOR_EXITED ? DISP_MSG_FLOOR_EXIT
                                                                     : DISP_MSG_FLOOR_UPDATE,
                                               floor, counts_snapshot);

                            state = APP_STATE_DOOR_OPEN;
                        }
                    } else {
                        failedAttempts[idxDataset]++;
                        ledOn(RED);
                        if (failedAttempts[idxDataset] >= MAX_FAILED_ATTEMPTS) {
                            userBlocked[idxDataset] = true;
                            writeString("ID BLOCKED");
                        } else {
                            writeString("BAD PASS");
                        }
                        state = APP_STATE_SHOW_MSG;
                    }
                }
                break;
            }

            case APP_STATE_DOOR_OPEN:
                /* Durante los 5 s de puerta abierta, DOUBLECLICK habilita cambio de clave */
                if (local_wheel_evt == DOUBLECLICK) {
                    ledOff(GREEN);
                    (void)handlePassInput(pass, DOUBLECLICK, &fullPass);
                    state = APP_STATE_CHANGE_PASS;
                }
                break;

            case APP_STATE_CHANGE_PASS: {
                PassInputState passSt = handlePassInput(pass, local_wheel_evt, &fullPass);
                if (passSt == PASS_CHANGE_CANCELLED || passSt == PASS_CANCELLED) {
                    state = APP_STATE_INITIAL;
                    App_EnterInitialState(id, pass, &fullPass, &idxDataset);
                } else if (passSt == PASS_CHANGE_CONFIRMED) {
                    user_t *user = &userDataset[idxDataset];
                    user->fullPass = fullPass;
                    changePass(user, pass);

                    ledOn(GREEN);
                    writeString("PASS CHANGED");
                    state = APP_STATE_SHOW_MSG;
                }
                break;
            }

            case APP_STATE_DISPLAY_INTENSITY: {
                IntensityState intSt = handleDisplayIntensity(local_wheel_evt);
                if (intSt == INTENSITY_CONFIRM) {
                    state = APP_STATE_INITIAL;
                    App_EnterInitialState(id, pass, &fullPass, &idxDataset);
                }
                break;
            }

            case APP_STATE_SHOW_MSG:
            default:
                /* Ignora giros/clics mientras se muestra cartel de error/confirmación */
                break;
        }

        /* Sincronizar estado actual en g_app */
        App_LockData(&err);
        g_app.state = state;
        App_UnlockData(&err);
    }
}

/* =========================================================================
 * THREAD 3: VISUALIZACIÓN EN MATRIZ LED VÍA DMA (Prioridad 6)
 * ========================================================================= */
#define MATRIX_ROW_DELAY_TICKS (OS_CFG_TICK_RATE_HZ / 2u)

static bool waitForMatrixFrame(void) {
    OS_ERR err;
    CPU_TS ts;
    /* Una señal por trama. Solo esta tarea espera al DMA. */
    OSSemPend(&DmaDoneSem, 50u, OS_OPT_PEND_BLOCKING, &ts, &err);
    matrixDiag.waitError = err;
    if (err == OS_ERR_TIMEOUT) matrixDiag.timeouts++;
    if (err != OS_ERR_NONE && ledMatrixIsBusy()) {
        /* Capturar el estado antes de que la reinicialización lo borre. */
        matrixDiag.dmaError = DMA0->ES;
        matrixDiag.remaining = DMA0->TCD[0].CITER_ELINKNO;
        ledOn(RED);
        ledMatrixInit();
    }
    return err == OS_ERR_NONE;
}

static void Task_Display(void *p_arg) {
    OS_ERR         err;
    OS_MSG_SIZE    msg_size;
    CPU_TS         ts;
    display_msg_t *p_msg;

    (void)p_arg;

    /* Inicializar driver de Matriz LED + DMA */
    if (!ledMatrixInit()) {
        ledOn(RED);
    }

    while (DEF_ON) {
        /* Espera bloqueado (0% CPU) hasta recibir un mensaje desde Task_AccessCtrl */
        p_msg = (display_msg_t *)OSQPend(&DisplayQueue,
                                         0u,
                                         OS_OPT_PEND_BLOCKING,
                                         &msg_size,
                                         &ts,
                                         &err);

        if (err != OS_ERR_NONE || !p_msg || msg_size != sizeof(*p_msg)) continue;

        matrixDiag.received++;
        for (unsigned i = 0; i < NUM_FLOORS; ++i) {
            matrixDiag.counts[i] = p_msg->floor_counts[i];
        }
        switch (p_msg->type) {
            case DISP_MSG_INIT:
            case DISP_MSG_RESET_COUNTS:
                ledMatrixUpdateFloors((const uint8_t[NUM_FLOORS]){0});
                break;
            case DISP_MSG_FLOOR_EXIT:
                ledMatrixUpdateFloors(p_msg->floor_counts);
                break;
            case DISP_MSG_FLOOR_UPDATE: {
                // Copiar el mensaje antes de dormir para no depender del pool circular.
                const display_msg_t entry = *p_msg;
                const OS_TICK start = OSTimeGet(&err);
                ledMatrixShowFirstRow(entry.floor_counts, entry.entering_floor);
                if (waitForMatrixFrame()) {
                    // Descontar el tiempo de transmisión de la primera trama.
                    OS_TICK elapsed = OSTimeGet(&err) - start;
                    if (elapsed < MATRIX_ROW_DELAY_TICKS) {
                        OSTimeDly(MATRIX_ROW_DELAY_TICKS - elapsed, OS_OPT_TIME_DLY, &err);
                    }
                }
                ledMatrixUpdateFloors(entry.floor_counts);
                break;
            }
            default:
                continue;
        }

        waitForMatrixFrame();
    }
}

/* =========================================================================
 * INICIALIZACIÓN DE LA APLICACIÓN (Llamada desde main.c antes de OSStart)
 * ========================================================================= */
void App_Init(void) {
    OS_ERR err;

    /* 1. Inicializar hardware base y periféricos del TP1 */
    initDisplay();
    if (ledsInit(WHITE)) {
        ledOff(WHITE);
    }
#ifdef ADMIN
    if (initUserSystem()) {
        ledOn(RED);
    }
#endif

    /* 2. Inicializar estado global en valores por defecto */
    memset(&g_app, 0, sizeof(g_app));
    g_app.state = APP_STATE_INITIAL;

    /* 3. Crear Mutex, Semáforo y Message Queue del kernel */
    OSMutexCreate(&AppDataMutex, "App Data Mutex", &err);
    OSSemCreate(&AccessWakeSem, "Access Wake Sem", 0u, &err);
    OSSemCreate(&DmaDoneSem, "DMA Done Sem", 0u, &err);
    OSQCreate(&DisplayQueue, "Display Msg Queue", DISPLAY_Q_SIZE, &err);

    /* 4. Crear los 3 Threads */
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

    /* 5. Inicializar drivers con interrupciones y callbacks RTOS */
    if (!cardInit(App_NotifyInputFromISR, App_GetTicks)) {
        ledOn(RED);
    }
    if (!wheelInit(App_NotifyWheelFromISR)) {
        ledOn(RED);
    }

    OS_AppTimeTickHookPtr = App_TimeTickHook;
    
    ftmDma_RegisterDoneCallback(App_DmaDoneFromISR);

}
