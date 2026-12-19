// Diagnóstico independiente, sin Micrium. Una trama por segundo.
#include "hardware.h"
#include "hal/led_matrix.h"
#include "hal/leds.h"
#include "mcal/ftm_dma.h"

void OS_CPU_PendSVHandler(void) {}
static volatile bool pending;
static volatile unsigned frames;
static void complete(void) {
    ++frames;
    pending = false;
    ledOn(GREEN);
}

void OS_CPU_SysTickHandler(void) {
    static unsigned ms, phase;
    if (++ms < 1000u) return;
    ms = 0;
    if (pending) {
        ledOn(RED);
        return;
    }
    pending = true;
    ledOn(BLUE);
    if (phase < 3) {
        static const rgb_t colors[] = {{10,0,0}, {0,10,0}, {0,0,10}};
        for (unsigned y = 0; y < MATRIX_ROWS; ++y)
            for (unsigned x = 0; x < MATRIX_COLS; ++x)
                ledMatrixSetPixel(x, y, colors[phase]);
        ledMatrixShow();
    } else {
        const uint8_t counts[NUM_FLOORS] = {1,2,4};
        ledMatrixUpdateFloors(counts, -1);
    }
    phase = (phase + 1u) % 5u;
}

int main(void) {
    hw_Init();
    ledsInit(WHITE);
    ftmDma_RegisterDoneCallback(complete);
    if (!ledMatrixInit() || SysTick_Config(SystemCoreClock / 1000u)) ledOn(RED);
    for (;;) __WFI();
}
