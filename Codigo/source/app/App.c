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
static void App_SendDisplayMsg(display_msg_type_t type, uint8_t updated_floor, const uint8_t *counts);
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
    OSSemPost(&DmaDoneSem, OS_OPT_POST_1, &err);
}

/* Publica un mensaje en la Message Queue hacia Task_Display sin bloquearse */
static void App_SendDisplayMsg(display_msg_type_t type, uint8_t updated_floor, const uint8_t *counts) {
    OS_ERR err;
    display_msg_t *msg = &DisplayMsgPool[DisplayMsgPoolIdx];
    DisplayMsgPoolIdx = (uint8_t)((DisplayMsgPoolIdx + 1u) % DISPLAY_Q_SIZE);

    msg->type          = type;
    msg->updated_floor = updated_floor;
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
}

/* Restaura el estado de reposo y el cartel inicial en el display de 7 segmentos */
static void App_EnterInitialState(char *id_buf, char *pass_buf, bool *full_pass, int8_t *idx_dataset) {
    OS_ERR err;

    memset(id_buf, 0, ID_LEN);
    memset(pass_buf, 0, PASS_LEN);
    *full_pass   = false;
    *idx_dataset = 0;

    turnOffDisplayLed(0);
    turnOffDisplayLed(1);
    turnOffDisplayLed(2);
    ledOff(RED);
    ledOff(GREEN);
    ledOn(BLUE);

    writeString("CLICK TO LOG IN - DOUBLE CLICK FOR INTENSITY");

    App_LockData(&err);
    g_app.state = APP_STATE_INITIAL;
    App_UnlockData(&err);
}

static void App_TimeTickHook(void) {
  displayTick();
}

/*void App_OS_TimeTickHook(void)
{
    displayTick();
}*/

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
    uint32_t      local_card_id;
    bool          local_card_err;
    bool          has_new_wheel;
    wheel_input_t local_wheel_evt;

    (void)p_arg;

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

        /* 2. Dormir hasta recibir entrada desde Task_Inputs o vencer timeout */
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
        local_card_id        = g_app.card_id;
        local_card_err       = g_app.card_read_error;
        g_app.new_card_flag  = false;

        has_new_wheel        = g_app.new_wheel_flag;
        local_wheel_evt      = g_app.wheel_evt;
        g_app.new_wheel_flag = false;
        g_app.wheel_evt      = IDLE;
        App_UnlockData(&err);

        /* 5. Atajo de Tarjeta Magnética (válido en INITIAL o mientras escribe ID) */
        if (has_new_card && ((state == APP_STATE_INITIAL) || (state == APP_STATE_INPUT_ID))) {
            ledOff(BLUE);
            if (local_card_err) {
                ledOn(RED);
                writeString("CARD ERROR");
                state = APP_STATE_SHOW_MSG;
            } else {
                /* Formatear uint32_t a 8 caracteres ASCII sin '\0' final para searchId() */
                char card_ascii[9];
                //snprintf(card_ascii, sizeof(card_ascii), "%08lu", (unsigned long)local_card_id);
                //memcpy(id, card_ascii, ID_LEN);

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
        if (!has_new_wheel || (local_wheel_evt == IDLE)) {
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
                        bool floor_full = false;

                        if (floor >= NUM_FLOORS) {
                            floor = FLOOR_1;
                        }

                        /* Limpiar intentos fallidos */
                        failedAttempts[idxDataset] = 0u;

                        /* Verificar tope de 4 personas bajo Mutex y tomar snapshot */
                        App_LockData(&err);
                        if (g_app.floor_counts[floor] < 4u) {
                            g_app.granted_floor = floor;
                            g_app.floor_counts[floor]++;
                            memcpy(counts_snapshot, g_app.floor_counts, NUM_FLOORS);
                        } else {
                            floor_full = true;
                        }
                        App_UnlockData(&err);

                        if (floor_full) {
                            ledOn(RED);
                            writeString("PISO LLENO"); 
                            state = APP_STATE_SHOW_MSG;
                        } else {
                            ledOn(GREEN);
                            turnOnDisplayLed(0);
                            turnOnDisplayLed(2);
                            writeString("DC TO CHANGE PASS");

                            /* Notificar inmediatamente a Task_Display vía Message Queue */
                            App_SendDisplayMsg(DISP_MSG_FLOOR_UPDATE, floor, counts_snapshot);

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
                    turnOffDisplayLed(0);
                    turnOffDisplayLed(2);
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

                    turnOnDisplayLed(1);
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

        if ((err == OS_ERR_NONE) && (p_msg != NULL)) {
            /* Esperar sin polling a que termine el frame DMA anterior (timeout 50 ms) */
            OSSemPend(&DmaDoneSem, 50u, OS_OPT_PEND_BLOCKING, &ts, &err);

            if ((err == OS_ERR_NONE) || (err == OS_ERR_TIMEOUT)) {
                switch (p_msg->type) {
                    case DISP_MSG_INIT:
                    case DISP_MSG_RESET_COUNTS:
                        ledMatrixClear();
                        ledMatrixShow();
                        break;

                    case DISP_MSG_FLOOR_UPDATE:
                        ledMatrixUpdateFloors(p_msg->floor_counts, p_msg->updated_floor);
                        break;

                    case DISP_MSG_ACCESS_DENIED:
                    default:
                        /* No se lanzó transferencia DMA, devolver el semáforo */
                        OSSemPost(&DmaDoneSem, OS_OPT_POST_1, &err);
                        break;
                }
            }
        }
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
    OSSemCreate(&DmaDoneSem, "DMA Done Sem", 1u, &err);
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
    if (!wheelInit(App_NotifyInputFromISR, App_GetTicks)) {
        ledOn(RED);
    }

    OS_AppTimeTickHookPtr = App_TimeTickHook;
    
    ftmDma_RegisterDoneCallback(App_DmaDoneFromISR);

    /* 6. Enviar dibujo inicial (contadores en 0) a Task_Display */
    App_SendDisplayMsg(DISP_MSG_INIT, 0u, g_app.floor_counts);
}
