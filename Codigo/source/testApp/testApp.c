#include "testApp.h"
#include "MK64F12.h"
#include "system_MK64F12.h"
#include <os.h>
#include <stdbool.h>

/* =========================================================================
 * HARDWARE DE LA FRDM-K64F (LED RGB + BOTÓN SW2)
 * ========================================================================= */
#define LED_RED_PIN         22u     // PTB22 (Activo bajo)
#define LED_BLUE_PIN        21u     // PTB21 (Activo bajo)
#define LED_GREEN_PIN       26u     // PTE26 (Activo bajo)
#define SW2_PIN             6u      // PTC6  (Activo bajo, Pull-Up)

/* Comandos enviados por la Message Queue */
#define CMD_TOGGLE_PAUSE    1u

/* =========================================================================
 * OBJETOS DEL RTOS
 * ========================================================================= */
#define TASK_BTN_PRIO       4u      // Mayor prioridad: respuesta inmediata al botón
#define TASK_LED_PRIO       5u      // Menor prioridad: secuencia visual
#define TASK_STK_SIZE       256u

static OS_TCB   TaskBtnTCB;
static CPU_STK  TaskBtnStk[TASK_STK_SIZE];

static OS_TCB   TaskLedTCB;
static CPU_STK  TaskLedStk[TASK_STK_SIZE];

static OS_SEM   Sw2Sem;             // Sincroniza ISR PORTC -> Task_Button
static OS_Q     LedCmdQueue;        // Comunica Task_Button -> Task_LED

/* =========================================================================
 * INICIALIZACIÓN DE GPIO E INTERRUPCIÓN DE SW2
 * ========================================================================= */
static void Hardware_Peripherals_Init(void) {
    /* 1. Clocks de Puertos B, C y E */
    SIM->SCGC5 |= SIM_SCGC5_PORTB_MASK | SIM_SCGC5_PORTC_MASK | SIM_SCGC5_PORTE_MASK;

    /* 2. Configurar LEDs como salida y apagarlos (1 = apagado) */
    PORTB->PCR[LED_RED_PIN]   = PORT_PCR_MUX(1u);
    PORTB->PCR[LED_BLUE_PIN]  = PORT_PCR_MUX(1u);
    PORTB->PCR[LED_GREEN_PIN] = PORT_PCR_MUX(1u);

    PTB->PSOR = (1u << LED_RED_PIN) | (1u << LED_BLUE_PIN);
    PTE->PSOR = (1u << LED_GREEN_PIN);

    PTB->PDDR |= (1u << LED_RED_PIN) | (1u << LED_BLUE_PIN);
    PTE->PDDR |= (1u << LED_GREEN_PIN);

    /* 3. Configurar SW2 (PTC6): GPIO + Pull-Up + Interrupción por flanco descendente (IRQC = 0xA) */
    PORTC->PCR[SW2_PIN] = PORT_PCR_MUX(1u) |
                          PORT_PCR_PE_MASK |
                          PORT_PCR_PS_MASK |
                          PORT_PCR_IRQC(0x0Au);
    PTC->PDDR &= ~(1u << SW2_PIN);

    /* 4. Habilitar interrupción de PORTC en el NVIC (Prioridad >= CPU_CFG_KA_IPL_BOUNDARY) */
    NVIC_SetPriority(PORTC_IRQn, 5u);
    NVIC_ClearPendingIRQ(PORTC_IRQn);
    NVIC_EnableIRQ(PORTC_IRQn);
}

static void LED_SetColor(uint8_t color_idx, bool active) {
    /* Apagar todos los LEDs */
    PTB->PSOR = (1u << LED_RED_PIN) | (1u << LED_BLUE_PIN);
    PTE->PSOR = (1u << LED_GREEN_PIN);

    if (!active) {
        return; // Si está pausado, quedan todos apagados
    }

    switch (color_idx) {
        case 0u: PTB->PCOR = (1u << LED_RED_PIN);   break; // Rojo
        case 1u: PTE->PCOR = (1u << LED_GREEN_PIN); break; // Verde
        case 2u: PTB->PCOR = (1u << LED_BLUE_PIN);  break; // Azul
        default: break;
    }
}

/* =========================================================================
 * RUTINA DE SERVICIO DE INTERRUPCIÓN (ISR) - BOTÓN SW2
 * ========================================================================= */
void PORTC_IRQHandler(void) {
    OS_ERR err;

    OSIntEnter();   // Avisa a Micrium que entramos a una ISR

    if (PORTC->ISFR & (1u << SW2_PIN)) {
        PORTC->ISFR = (1u << SW2_PIN);  // Limpiar flag de interrupción (w1c)

        /* Despertar a Task_Button sin bloquear */
        OSSemPost(&Sw2Sem, OS_OPT_POST_1, &err);
    }

    OSIntExit();    // Avisa a Micrium que salimos; si despertó una tarea más prioritaria, hace Context Switch
}

/* =========================================================================
 * THREAD 1: GESTIÓN DEL BOTÓN SW2 (SIN POLLING)
 * ========================================================================= */
static void Task_Button(void *p_arg) {
    OS_ERR err;
    CPU_TS ts;

    (void)p_arg;

    /* Inicializar el timer SysTick del hardware al arrancar la primera tarea */
    OS_CPU_SysTickInitFreq(SystemCoreClock);

    while (DEF_ON) {
        /* Duerme (0% CPU) hasta que PORTC_IRQHandler postee el semáforo */
        OSSemPend(&Sw2Sem, 0u, OS_OPT_PEND_BLOCKING, &ts, &err);

        if (err == OS_ERR_NONE) {
            /* Anti-rebote (debounce) de 40 ms cediendo la CPU */
            OSTimeDlyHMSM(0u, 0u, 0u, 40u, OS_OPT_TIME_HMSM_STRICT, &err);

            /* Verificar que el botón sigue presionado (0 lógico) tras el rebote */
            if ((PTC->PDIR & (1u << SW2_PIN)) == 0u) {
                OSQPost(&LedCmdQueue,
                        (void *)CMD_TOGGLE_PAUSE,
                        sizeof(uint32_t),
                        OS_OPT_POST_FIFO,
                        &err);
            }
        }
    }
}

/* =========================================================================
 * THREAD 2: SECUENCIA DEL LED RGB (CON MEMORIA DE ESTADO)
 * ========================================================================= */
static void Task_LED(void *p_arg) {
    OS_ERR      err;
    OS_MSG_SIZE msg_size;
    CPU_TS      ts;
    void       *p_msg;

    uint8_t     current_color = 0u;     // 0: Rojo, 1: Verde, 2: Azul
    bool        is_running    = true;   // Arranca encendiendo colores

    (void)p_arg;

    /* Encender el primer color (Rojo) inmediatamente */
    LED_SetColor(current_color, is_running);

    while (DEF_ON) {
        /* Si está corriendo, espera mensaje con timeout de 1000 ticks (1 seg).
         * Si está pausado, espera indefinidamente (0u) hasta que vuelvan a tocar SW2. */
        OS_TICK timeout = is_running ? 1000u : 0u;

        p_msg = OSQPend(&LedCmdQueue,
                        timeout,
                        OS_OPT_PEND_BLOCKING,
                        &msg_size,
                        &ts,
                        &err);

        if (err == OS_ERR_NONE) {
            /* Llegó comando desde Task_Button */
            if ((uint32_t)p_msg == CMD_TOGGLE_PAUSE) {
                is_running = !is_running;
                /* Si se pausa, apaga. Si se reanuda, vuelve a prender el color exacto donde estaba */
                LED_SetColor(current_color, is_running);
            }
        } else if (err == OS_ERR_TIMEOUT && is_running) {
            /* Pasó 1 segundo sin eventos: avanzar al siguiente color */
            current_color = (current_color + 1u) % 3u;
            LED_SetColor(current_color, true);
        }
    }
}

/* =========================================================================
 * APP_INIT (LLAMADA DESDE MAIN ANTES DE OSSTART)
 * ========================================================================= */
void App_Init(void) {
    OS_ERR err;

    Hardware_Peripherals_Init();

    OSSemCreate(&Sw2Sem, "SW2 Semaphore", 0u, &err);
    OSQCreate(&LedCmdQueue, "LED Command Queue", 5u, &err);

    OSTaskCreate(&TaskBtnTCB,
                 "Button SW2 Task",
                 Task_Button,
                 (void *)0,
                 TASK_BTN_PRIO,
                 &TaskBtnStk[0],
                 TASK_STK_SIZE / 10u,
                 TASK_STK_SIZE,
                 0u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);

    OSTaskCreate(&TaskLedTCB,
                 "LED Sequence Task",
                 Task_LED,
                 (void *)0,
                 TASK_LED_PRIO,
                 &TaskLedStk[0],
                 TASK_STK_SIZE / 10u,
                 TASK_STK_SIZE,
                 0u, 0u, (void *)0,
                 (OS_OPT_TASK_STK_CHK | OS_OPT_TASK_STK_CLR),
                 &err);
}
