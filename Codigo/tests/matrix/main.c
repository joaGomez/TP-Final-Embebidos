// Diagnóstico independiente, sin Micrium. Ingresos por piso con dos tramas separadas 500 ms.
#include "hardware.h"
#include "hal/led_matrix.h"
#include "hal/leds.h"
#include "hal/display.h"
#include "mcal/ftm_dma.h"

void OS_CPU_PendSVHandler(void) {}
static volatile bool pending;
static volatile unsigned frames;
static void complete(void) {
    ++frames;
    pending = false;
    ledOn(GREEN);
}

// Mismos cuatro LEDs para todos los canales, sin los indicadores amarillos.
static void testChannels(unsigned index) {
    static const struct { char label[5]; rgb_t color; } tests[] = {
        {"R020", {20,0,0}}, {"G020", {0,20,0}},
        {"B020", {0,0,20}}, {"B064", {0,0,64}},
        {"B255", {0,0,255}}, {"RB20", {20,0,20}},
        {"RB64", {20,0,64}}, {"8888", {20,20,20}}
    };
    writeString(tests[index].label);
    ledMatrixClear();
    for (unsigned x = 2; x < 4; ++x)
        for (unsigned y = 0; y < 2; ++y)
            ledMatrixSetPixel(x, y, tests[index].color);
    pending = true;
    ledMatrixShow();
}

void OS_CPU_SysTickHandler(void) {
    static const uint8_t floors[] = {0,1,2, 1,2,0, 2,0,1, 0,2,1};
    static uint8_t counts[NUM_FLOORS];
    static unsigned ms, phase;
    displayTick();
    if (++ms < 500u) return;
    ms = 0;
    if (pending) {
        ledOn(RED);
        return;
    }
    unsigned step = phase++;
    if (phase == 64u) phase = 0;
    // Ocho pruebas de dos segundos antes de simular los ingresos.
    if (step < 32u) {
        if (step % 4u == 0) testChannels(step / 4u);
        return;
    }
    step -= 32u;
    if (step == 0) {
        for (unsigned f = 0; f < NUM_FLOORS; ++f) counts[f] = 0;
        writeString("0000");
        pending = true;
        ledMatrixUpdateFloors(counts);
    } else if (step >= 2 && step < 26) {
        unsigned floor = floors[(step - 2) / 2];
        pending = true;
        if ((step & 1u) == 0) {
            ++counts[floor];
            char label[] = "P1-1";
            label[1] = '1' + floor;
            label[3] = '0' + counts[floor];
            writeString(label);
            ledMatrixShowFirstRow(counts, floor);
        } else {
            ledMatrixUpdateFloors(counts);
        }
    }
}

int main(void) {
    hw_Init();
    initDisplay();
    ledsInit(WHITE);
    ftmDma_RegisterDoneCallback(complete);
    if (!ledMatrixInit() || SysTick_Config(SystemCoreClock / 1000u)) ledOn(RED);
    for (;;) __WFI();
}
