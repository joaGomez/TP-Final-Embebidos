#include "hal/wheel.h"
#include "hal/board.h"
#include "hal/IRQN_Ports.h"
#include "mcal/gpio.h"
#include "hardware.h"
#include <stddef.h>

#define WHEEL_EVT_QUEUE_SIZE    8u
#define TWO_BIT_MASK            0x03u

/* =========================================================================
 * VARIABLES INTERNAS DEL DRIVER
 * ========================================================================= */
static wheel_ready_cb_t     onWheelReadyCb      = NULL;
static wheel_get_ticks_cb_t getTicksCb          = NULL;

/* Cola circular interna de eventos generados por la ISR */
static volatile wheel_input_t evtQueue[WHEEL_EVT_QUEUE_SIZE];
static volatile uint8_t       qHead             = 0u;
static volatile uint8_t       qTail             = 0u;
static volatile uint8_t       qCount            = 0u;

/* Estado de cuadratura (canales A y B) */
static volatile uint8_t       prevAB            = 0u;
static volatile int8_t        quadAcc           = 0;

/* Estado temporal del pulsador (canal D - activo bajo con pull-up) */
static volatile bool          btnIsDown         = false;
static volatile bool          waitingSecondClick = false;
static volatile uint32_t      lastBtnEdgeTime   = 0u;
static volatile uint32_t      btnDownTime       = 0u;
static volatile uint32_t      firstClickUpTime  = 0u;

/* Tabla de transición en cuadratura */
static const int8_t quadTable[4][4] = {
    /* curr: 00, 01, 10, 11   | prev */
    {  0, -1, +1,  0 },    /* 00 */
    { +1,  0,  0, -1 },    /* 01 */
    { -1,  0,  0, +1 },    /* 10 */
    {  0, +1, -1,  0 }     /* 11 */
};

/* =========================================================================
 * FUNCIONES PRIVADAS
 * ========================================================================= */
static void wheelHandler(void);
static void pushEventFromISR(wheel_input_t evt);
static void checkDoubleClickTimeout(void);

static void pushEventFromISR(wheel_input_t evt)
{
    if (evt == IDLE) {
        return;
    }

    if (qCount < WHEEL_EVT_QUEUE_SIZE) {
        evtQueue[qHead] = evt;
        qHead = (uint8_t)((qHead + 1u) % WHEEL_EVT_QUEUE_SIZE);
        qCount++;
    }

    if (onWheelReadyCb != NULL) {
        onWheelReadyCb();
    }
}

static void checkDoubleClickTimeout(void)
{
    if (!waitingSecondClick || (getTicksCb == NULL)) {
        return;
    }

    uint32_t now = getTicksCb();

    /* Si el botón no está apretado y ya venció la ventana de doble clic -> confirmar CLICK */
    if (!btnIsDown && ((now - firstClickUpTime) >= WHEEL_DOUBLE_CLICK_MS)) {
        __disable_irq();
        if (waitingSecondClick && !btnIsDown) {
            waitingSecondClick = false;
            if (qCount < WHEEL_EVT_QUEUE_SIZE) {
                evtQueue[qHead] = CLICK;
                qHead = (uint8_t)((qHead + 1u) % WHEEL_EVT_QUEUE_SIZE);
                qCount++;
            }
        }
        __enable_irq();
    }
}

/* =========================================================================
 * INICIALIZACIÓN
 * ========================================================================= */
bool wheelInit(wheel_ready_cb_t on_input_cb, wheel_get_ticks_cb_t get_ticks_cb)
{
    onWheelReadyCb = on_input_cb;
    getTicksCb     = get_ticks_cb;

    if (!gpioInit(PIN_RCHA) ||
        !gpioInit(PIN_RCHB) ||
        !gpioInit(PIN_RCHD)) {
        return false;
    }

    gpioMode(PIN_RCHA, INPUT);
    gpioMode(PIN_RCHB, INPUT);
    gpioMode(PIN_RCHD, INPUT);

    gpioPullUp(PIN_RCHA);
    gpioPullUp(PIN_RCHB);
    gpioPullUp(PIN_RCHD);

    /* Leer estado inicial de reposo antes de habilitar interrupciones */
    uint8_t a = gpioRead(PIN_RCHA) ? 1u : 0u;
    uint8_t b = gpioRead(PIN_RCHB) ? 1u : 0u;
    prevAB    = (uint8_t)((a << 1u) | b);
    btnIsDown = !gpioRead(PIN_RCHD);

    /* Interrupción por ambos flancos (subida y bajada) en los 3 canales */
    bothEdgesIRQC(PIN_RCHA);
    bothEdgesIRQC(PIN_RCHB);
    bothEdgesIRQC(PIN_RCHD);

    cleanFlags(PIN_RCHA);
    cleanFlags(PIN_RCHB);
    cleanFlags(PIN_RCHD);

    /* Habilitar NVIC y registrar callback en el/los puertos correspondientes */
    uint8_t portA = PIN2PORT(PIN_RCHA);
    uint8_t portB = PIN2PORT(PIN_RCHB);
    uint8_t portD = PIN2PORT(PIN_RCHD);

    init_nvic(portA);
    setCallbacks(portA, wheelHandler, 1u);

    if (portB != portA) {
        init_nvic(portB);
        setCallbacks(portB, wheelHandler, 1u);
    }
    if ((portD != portA) && (portD != portB)) {
        init_nvic(portD);
        setCallbacks(portD, wheelHandler, 1u);
    }

    return true;
}

/* =========================================================================
 * HANDLER DE INTERRUPCIÓN (Ejecutado dentro de PORTx_IRQHandler)
 * ========================================================================= */
static void wheelHandler(void)
{
    PORT_Type * const pPorts[5] = PORT_BASE_PTRS;

    uint8_t portA = PIN2PORT(PIN_RCHA);
    uint8_t portB = PIN2PORT(PIN_RCHB);
    uint8_t portD = PIN2PORT(PIN_RCHD);

    uint32_t maskA = (1u << PIN2NUM(PIN_RCHA));
    uint32_t maskB = (1u << PIN2NUM(PIN_RCHB));
    uint32_t maskD = (1u << PIN2NUM(PIN_RCHD));

    bool irqA = (pPorts[portA]->ISFR & maskA) != 0u;
    bool irqB = (pPorts[portB]->ISFR & maskB) != 0u;
    bool irqD = (pPorts[portD]->ISFR & maskD) != 0u;

    uint32_t now = (getTicksCb != NULL) ? getTicksCb() : 0u;

    /* ---------------------------------------------------------------------
     * 1. GIRO EN CUADRATURA (Canales A y B)
     * --------------------------------------------------------------------- */
    if (irqA || irqB) {
        if (irqA) { cleanFlags(PIN_RCHA); }
        if (irqB) { cleanFlags(PIN_RCHB); }

        uint8_t a = gpioRead(PIN_RCHA) ? 1u : 0u;
        uint8_t b = gpioRead(PIN_RCHB) ? 1u : 0u;
        uint8_t currAB = (uint8_t)((a << 1u) | b) & TWO_BIT_MASK;

        int8_t delta = quadTable[prevAB][currAB];
        prevAB = currAB;
        quadAcc += delta;

        if (quadAcc >= WHEEL_STEPS_PER_DETENT) {
            quadAcc = 0;
            pushEventFromISR(RIGHTTURN);
        } else if (quadAcc <= -WHEEL_STEPS_PER_DETENT) {
            quadAcc = 0;
            pushEventFromISR(LEFTTURN);
        }
    }

    /* ---------------------------------------------------------------------
     * 2. PULSADOR DEL ENCODER (Canal D - Con debounce y timestamps)
     * --------------------------------------------------------------------- */
    if (irqD) {
        cleanFlags(PIN_RCHD);

        /* Filtro anti-rebote mecánico: ignorar flancos muy cercanos */
        if ((now - lastBtnEdgeTime) < WHEEL_DEBOUNCE_MS) {
            return;
        }
        lastBtnEdgeTime = now;

        bool currentPressed = !gpioRead(PIN_RCHD); // Activo en bajo

        if (currentPressed && !btnIsDown) {
            /* Flanco de bajada válido: el usuario acaba de presionar el botón */
            btnIsDown   = true;
            btnDownTime = now;
        } else if (!currentPressed && btnIsDown) {
            /* Flanco de subida válido: el usuario acaba de soltar el botón */
            btnIsDown = false;
            uint32_t holdDuration = now - btnDownTime;

            if (holdDuration >= WHEEL_CLICK_HOLD_MS) {
                /* Pulsación larga -> emitir CLICKHOLD inmediatamente */
                waitingSecondClick = false;
                pushEventFromISR(CLICKHOLD);
            } else {
                /* Pulsación corta -> evaluar si es 1er clic o 2do clic */
                if (waitingSecondClick && ((now - firstClickUpTime) <= WHEEL_DOUBLE_CLICK_MS)) {
                    waitingSecondClick = false;
                    pushEventFromISR(DOUBLECLICK);
                } else {
                    waitingSecondClick = true;
                    firstClickUpTime   = now;
                    /* Despertamos a Task_Inputs para que arme su timeout de doble clic */
                    if (onWheelReadyCb != NULL) {
                        onWheelReadyCb();
                    }
                }
            }
        }
    }
}

/* =========================================================================
 * API PÚBLICA PARA Task_Inputs
 * ========================================================================= */
bool wheelAvailable(void)
{
    checkDoubleClickTimeout();
    return (qCount > 0u);
}

wheel_input_t readWheel(void)
{
    checkDoubleClickTimeout();

    if (qCount == 0u) {
        return IDLE;
    }

    __disable_irq();
    wheel_input_t evt = evtQueue[qTail];
    qTail = (uint8_t)((qTail + 1u) % WHEEL_EVT_QUEUE_SIZE);
    qCount--;
    __enable_irq();

    return evt;
}

uint32_t wheelGetPendingTimeoutMs(void)
{
    if (getTicksCb == NULL) {
        return 0u;
    }

    __disable_irq();
    bool     waiting = waitingSecondClick;
    bool     down    = btnIsDown;
    uint32_t upTime  = firstClickUpTime;
    __enable_irq();

    if (!waiting || down) {
        return 0u;
    }

    uint32_t elapsed = getTicksCb() - upTime;
    if (elapsed >= WHEEL_DOUBLE_CLICK_MS) {
        return 1u; // Ya venció, despertar en el próximo tick para emitir CLICK
    }

    return (WHEEL_DOUBLE_CLICK_MS - elapsed);
}