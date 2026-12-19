// Diagnóstico independiente. El punto indica que el nivel leído no coincide.
#include "hardware.h"
#include "hal/board.h"
#include "hal/leds.h"
#include "hal/display.h"

// El vector del proyecto referencia Micrium. Esta prueba usa SysTick sin IRQ.
void OS_CPU_PendSVHandler(void) {}
void OS_CPU_SysTickHandler(void) {}

static void show(uint8_t color, pin_t pin, const char *label)
{
    ledOn(color);
    cleanDisplay();
    for (unsigned i = 0; i < DIGITS; ++i) writeCharacter(label[i], i, false);
    for (unsigned ms = 0; ms < 3000; ++ms) {
        while (!(SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk)) {}
        enableDot(3, gpioRead(pin) != LED_ACTIVE);
        displayTick();
    }
}

int main(void)
{
    hw_Init();
    initDisplay();
    ledsInit(WHITE);
    SysTick->LOAD = SystemCoreClock / 1000u - 1u;
    SysTick->VAL = 0;
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    for (;;) {
        show(RED, PIN_LED_RED, "ROJO");
        show(GREEN, PIN_LED_GREEN, "VERD");
        show(BLUE, PIN_LED_BLUE, "AZUL");
    }
}
