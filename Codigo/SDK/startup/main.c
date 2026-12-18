/***************************************************************************//**
  @file     main.c
  @brief    FW main
  @author   Nicolás Magliola
 ******************************************************************************/

/*
#include "hardware.h"
#include <os.h>
#include <cpu.h>

void App_Init (void);



int main(void) {
    OS_ERR err;

    hw_Init();            Inicializa relojes (PLL/SystemCoreClock) y placa base
    CPU_Init();           Inicializa servicios de CPU de Micrium (timestamps/crit)
    OSInit(&err);         Inicializa estructuras internas de uC/OS-III

    App_Init();           Crea tareas, mutex, semáforos, colas e inicializa periféricos

    OSStart(&err);        Inicia el scheduler (no retorna nunca)

    while (DEF_ON) { }
    return 0;
}*/



#include "hardware.h"
#include "hal/display.h"
#include <stdint.h>

static void delay_ms(volatile uint32_t ms) {
    /* Delay bloqueante simple aproximado para 100 MHz */
    while (ms--) {
        for (volatile uint32_t i = 0; i < 10000u; i++) {
            __NOP();
        }
    }
}

int main(void) {
    hw_Init();
    initDisplay();

    /* Escribir todos ceros */
    writeString("0000");

    while (1) {
        displayTick();
        delay_ms(1);
    }
}
