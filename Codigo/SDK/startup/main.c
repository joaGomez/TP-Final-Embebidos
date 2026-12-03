/***************************************************************************//**
  @file     main.c
  @brief    FW main
  @author   Nicolás Magliola
 ******************************************************************************/

#include "hardware.h"
#include <os.h>

void App_Init (void);
void App_Run (void);


int main (void)
{
	OS_ERR err;

	hw_Init();              // Inicializa relojes y placa (del SDK del TP1)
	OSInit(&err);           // Inicializa estructuras internas de Micrium uC/OS-III
	OSStart(&err);          // Entrega el control de la CPU al Scheduler del RTOS

	while (1) { }           // Nunca debería llegar aquí
	return 0;
    //hw_Init();
    //hw_DisableInterrupts();
    //App_Init(); /* Program-specific setup */
    //hw_EnableInterrupts();

    //__FOREVER__
    //    App_Run(); /* Program-specific loop  */
}
