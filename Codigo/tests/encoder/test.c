// Desde Codigo: cc -Itests/encoder -Isource tests/encoder/test.c source/hal/wheel.c source/app/{id_input,pass_input,utils}.c -o /tmp/test-wheel && /tmp/test-wheel
#include <assert.h>
#include "hardware.h"
#include "hal/board.h"
#include "hal/IRQN_Ports.h"
#include "hal/card.h"
#include "hal/leds.h"
#include "app/id_input.h"
#include "app/pass_input.h"

mock_port_t portB, portD;
static pCallBack_t irq[5];
static bool pressed, dot[4];
static char screen[4];
static unsigned notifications;
static void notify(void) { notifications++; }
void setCallbacks(uint8_t port, pCallBack_t cb, uint8_t slot) { irq[port] = cb; }
void init_nvic(uint8_t port) {}
bool gpioInit(pin_t pin) { return true; }
void gpioMode(pin_t pin, uint8_t mode) {}
void gpioPullUp(pin_t pin) {}
void cleanFlags(pin_t pin) {}
void bothEdgesIRQC(pin_t pin) {}
bool gpioRead(pin_t pin) { assert(pin == PIN_RCHD); return !pressed; }
bool cardAvailable(void) { return false; }
void processCardData(void) {}
uint32_t cardRead(char *id) { return 0; }
bool ledOn(uint8_t color) { return false; }
void cleanDisplay(void) {}
bool writeCharacter(char c, uint8_t i, bool blink) { screen[i] = c; return true; }
void enableDot(uint8_t i, bool value) { dot[i] = value; }

static void ticks(unsigned n) { while (n--) wheelTick(); }
static void button(bool value, unsigned ms) {
    pressed = value;
    portD.ISFR = 2;
    irq[PD]();
    ticks(ms);
}
static void rotate(const char *states) {
    while (*states) {
        unsigned ab = *states++ - '0';
        portB.PDIR = ((ab & 2) ? 4 : 0) | ((ab & 1) ? 8 : 0);
        portB.ISFR = 12;
        irq[PB]();
    }
}
static void expect(wheel_input_t event) {
    assert(readWheel() == event);
    if (event != IDLE) { assert(notifications); notifications--; }
    else assert(!notifications);
}
int main(void) {
    portB.PDIR = 12;
    assert(wheelInit(notify));
    rotate("2323"); rotate("2023"); rotate("03"); expect(IDLE);
    rotate("2320201013"); expect(RIGHTTURN); expect(IDLE);
    for (int i = 0; i < 8; i++) rotate("20131023");
    for (int i = 0; i < 8; i++) { expect(RIGHTTURN); expect(LEFTTURN); }
    expect(IDLE);
    button(true, 3); button(false, 2); button(true, 60);
    button(false, 5); button(true, 2); button(false, 20);
    ticks(WHEEL_DOUBLE_CLICK_MS - WHEEL_DEBOUNCE_MS - 1); expect(IDLE); ticks(1); expect(CLICK);
    button(true, 50); button(false, 180); button(true, 150); button(false, 300);
    expect(DOUBLECLICK); expect(IDLE);
    button(true, 1000); button(false, 20); expect(CLICKHOLD);
    button(true, 50); button(false, 40); rotate("2013");
    expect(CLICK); expect(RIGHTTURN); ticks(300); expect(IDLE);

    // Barrido de pausas entre soltar y volver a presionar, con ticks de 1 ms.
    for (unsigned gap = 10; gap <= 500; ++gap) {
        button(true, 80); button(false, gap);
        button(true, 80); button(false, 400);
        if (gap < WHEEL_DEBOUNCE_MS) expect(CLICK);
        else if (gap < WHEEL_DOUBLE_CLICK_MS) expect(DOUBLECLICK);
        else { expect(CLICK); expect(CLICK); }
        expect(IDLE);
    }

    // Segundo flanco casi al límite, con rebotes y liberación tardía.
    button(true, 70); button(false, WHEEL_DOUBLE_CLICK_MS - 1);
    button(true, 4); button(false, 4); button(true, 180); button(false, 400);
    expect(DOUBLECLICK); expect(IDLE);
    button(true, 80); button(false, WHEEL_DOUBLE_CLICK_MS + 1);
    button(true, 60); button(false, 400);
    expect(CLICK); expect(CLICK); expect(IDLE);
    button(true, 60); button(false, 345); button(true, 8); button(false, 400);
    expect(CLICK); expect(IDLE);

    char id[ID_LEN], pass[PASS_LEN];
    bool full = false;
    initIdInput(); assert(screen[0] == '0');
    handleIdInput(id, CLICK); assert(dot[0]);
    handleIdInput(id, RIGHTTURN); assert(screen[0] == '1');
    handleIdInput(id, LEFTTURN); assert(screen[0] == '0');
    assert(handleIdInput(id, DOUBLECLICK) == ID_CONFIRMED);
    initIdInput(); handleIdInput(id, CLICK);
    assert(handleIdInput(id, CLICKHOLD) == ID_CANCELLED);
    initPassInput(); handlePassInput(pass, CLICK, &full);
    handlePassInput(pass, RIGHTTURN, &full); assert(screen[0] == '1');
    handlePassInput(pass, LEFTTURN, &full); assert(screen[0] == '0');
    assert(handlePassInput(pass, DOUBLECLICK, &full) == PASS_EDIT);
    for (int i = 1; i <= 3; ++i) {
        handlePassInput(pass, RIGHTTURN, &full);
        handlePassInput(pass, CLICK, &full);
        handlePassInput(pass, RIGHTTURN, &full);
        if (i < 3) handlePassInput(pass, CLICK, &full);
    }
    assert(handlePassInput(pass, DOUBLECLICK, &full) == PASS_CONFIRMED);
    assert(!full && pass[3] == '1');
}
