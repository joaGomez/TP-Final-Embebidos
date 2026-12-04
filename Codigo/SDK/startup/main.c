/***************************************************************************//**
  @file     main.c
  @brief    FW main
  @author   Nicolás Magliola
 ******************************************************************************/

#include "hardware.h"
#include "testApp/testApp.h"
#include <os.h>

int main(void) {
    OS_ERR err;

    hw_Init();          // Inicializa relojes y placa base
    OSInit(&err);       // Inicializa estructuras internas de Micrium uC/OS-III

    App_Init();         // Crea tareas, semáforos, colas e inicializa periféricos

    OSStart(&err);      // Inicia el multitasking (no retorna nunca)

    while (DEF_ON) { }
    return 0;
}
