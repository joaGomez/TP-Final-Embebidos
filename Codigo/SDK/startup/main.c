/***************************************************************************//**
  @file     main.c
  @brief    FW main
  @author   Nicolás Magliola
 ******************************************************************************/

#include "hardware.h"
#include <os.h>
#include <cpu.h>

void App_Init (void);



int main(void) {
    OS_ERR err;

    hw_Init();            /* Inicializa relojes (PLL/SystemCoreClock) y placa base */
    CPU_Init();           /* Inicializa servicios de CPU de Micrium (timestamps/crit) */
    OSInit(&err);         /* Inicializa estructuras internas de uC/OS-III */

    App_Init();           /* Crea tareas, mutex, semáforos, colas e inicializa periféricos */

    OSStart(&err);        /* Inicia el scheduler (no retorna nunca) */

    while (DEF_ON) { }
    return 0;
}
