#include "hal/wheel.h"
#include "hal/board.h"
#include "hal/IRQN_Ports.h"
#include "hardware.h"
#include <stddef.h>

#define QUEUE_SIZE 16u
#define MASK(pin) (1u << PIN2NUM(pin))

_Static_assert(PIN2PORT(PIN_RCHA) == PB && PIN2PORT(PIN_RCHB) == PB,
               "Leer ambos canales en una sola muestra de GPIOB");
_Static_assert(PIN2PORT(PIN_RCHD) == PD, "SW usa PORTD");

_Static_assert(WHEEL_DOUBLE_CLICK_MS > WHEEL_DEBOUNCE_MS, "Ventana de doble clic demasiado corta");

static wheel_ready_cb_t notify;
static volatile wheel_input_t queue[QUEUE_SIZE];
static volatile uint8_t head, tail, count;
static uint8_t previous, rest;
static int8_t steps;
static volatile uint16_t debounce, clickWindow;
static bool down, second;
static uint16_t held;

static const int8_t delta[4][4] = {
    /* 00  01  10  11 */
    {   0, -1,  1,  0 },
    {   1,  0,  0, -1 },
    {  -1,  0,  0,  1 },
    {   0,  1, -1,  0 }
};

static uint8_t readAB(void)
{
    uint32_t sample = GPIOB->PDIR;
    return ((sample & MASK(PIN_RCHA)) ? 2u : 0u) |
           ((sample & MASK(PIN_RCHB)) ? 1u : 0u);
}

/* Productores: PORTB y SysTick. Proteger la cola, nunca el callback del RTOS. */
static bool enqueueLocked(wheel_input_t event)
{
    bool added = count < QUEUE_SIZE;
    if (added) {
        queue[head] = event;
        head = (head + 1u) % QUEUE_SIZE;
        count++;
    }
    return added;
}

wheel_input_t readWheel(void)
{
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    wheel_input_t event = IDLE;
    if (count) {
        event = queue[tail];
        tail = (tail + 1u) % QUEUE_SIZE;
        count--;
    }
    __set_PRIMASK(saved);
    return event;
}

static void onRotation(void)
{
    uint32_t pending = PORTB->ISFR & (MASK(PIN_RCHA) | MASK(PIN_RCHB));
    if (!pending) return;
    PORTB->ISFR = pending;
    uint8_t ab = readAB();
    /* Un salto de dos bits no permite inferir el sentido. Los rebotes de
       un solo contacto se cancelan al recorrer la tabla en sentido inverso. */
    if ((previous ^ ab) == 3u) steps = 0;
    else steps += delta[previous][ab];
    previous = ab;
    if (ab != rest) return;

    int8_t cycle = steps;
    steps = 0;
    if (cycle != WHEEL_STEPS_PER_DETENT && cycle != -WHEEL_STEPS_PER_DETENT) return;
    /* Un giro después de soltar confirma el clic antes de editar el dígito. */
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    bool clicked = false;
    // No separar un doble clic por un giro al apretar el pulsador.
    if (clickWindow && debounce) {
        __set_PRIMASK(saved);
        return;
    }
    if (clickWindow) {
        clickWindow = 0;
        clicked = enqueueLocked(CLICK);
    }
    // En esta placa el giro horario sigue AB = 11, 10, 00, 01, 11.
    bool turned = enqueueLocked(cycle < 0 ? RIGHTTURN : LEFTTURN);
    __set_PRIMASK(saved);
    if (clicked && notify) notify();
    if (turned && notify) notify();
}

static void onButtonEdge(void)
{
    if (PORTD->ISFR & MASK(PIN_RCHD)) {
        cleanFlags(PIN_RCHD);
        debounce = WHEEL_DEBOUNCE_MS;
    }
}

/* Tick de 1 ms. Solo se lee SW al vencer el plazo desde el último flanco. */
void wheelTick(void)
{
    if (!debounce && !down && !clickWindow) return;
    wheel_input_t event = IDLE;
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    if (down && held < WHEEL_CLICK_HOLD_MS) held++;
    // Esperar la validación del segundo flanco aunque la ventana venza
    // durante el antirrebote. Un pulso espurio no reinicia la ventana.
    if (clickWindow > 1u) clickWindow--;
    else if (clickWindow && !debounce) {
        clickWindow = 0;
        event = CLICK;
    }
    if (debounce && --debounce == 0u) {
        bool pressed = !gpioRead(PIN_RCHD);
        if (pressed != down) {
            down = pressed;
            if (pressed) {
                held = 0;
                second = clickWindow != 0u;
                clickWindow = 0;
            } else if (held >= WHEEL_CLICK_HOLD_MS) {
                event = CLICKHOLD;
            } else if (second) {
                event = DOUBLECLICK;
            } else {
                // La primera liberación ya lleva 20 ms estable.
                clickWindow = WHEEL_DOUBLE_CLICK_MS - WHEEL_DEBOUNCE_MS;
            }
        }
    }
    bool added = event != IDLE && enqueueLocked(event);
    __set_PRIMASK(saved);
    if (added && notify) notify();
}

bool wheelInit(wheel_ready_cb_t callback)
{
    const pin_t pins[] = {PIN_RCHA, PIN_RCHB, PIN_RCHD};
    for (unsigned i = 0; i < 3; ++i) {
        if (!gpioInit(pins[i])) return false;
        gpioMode(pins[i], INPUT);
        gpioPullUp(pins[i]);
    }
    notify = callback;
    head = tail = count = 0;
    previous = rest = readAB();
    steps = 0;
    down = !gpioRead(PIN_RCHD);
    second = false;
    held = debounce = clickWindow = 0;
    setCallbacks(PB, onRotation, 1u);
    setCallbacks(PD, onButtonEdge, 1u);
    for (unsigned i = 0; i < 3; ++i) {
        cleanFlags(pins[i]);
        bothEdgesIRQC(pins[i]);
    }
    init_nvic(PB);
    init_nvic(PD);
    return true;
}
