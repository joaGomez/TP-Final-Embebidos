#include "mcal/gpio.h"
#include "hardware.h"
#include "hal/IRQN_Ports.h"
#include "hal/board.h"
#include <os.h>
#include <stddef.h>

#define CANT_PUERTOS            5u
#define MAX_INTERRUPT           8u

/* Prioridad NVIC >= CPU_CFG_KA_IPL_BOUNDARY (4) para permitir llamadas a Micrium */
#define PORT_IRQ_DEFAULT_PRIO   5u

static pCallBack_t pCallBackList[CANT_PUERTOS][MAX_INTERRUPT] = {0};

void toggleInterruptFlag(bool fte) {
    gpioWrite(PIN_INTERRUPTION_FLAG, fte);
}

/* Función interna común para despachar los callbacks de cualquier puerto */
static void dispatchPortIRQ(uint8_t port, PORT_Type *pPortBase)
{
    OSIntEnter();   /* Obligatorio al entrar a cualquier ISR Kernel-Aware */

    for (uint8_t i = 0u; i < MAX_INTERRUPT; i++)
    {
        if (pCallBackList[port][i] != NULL)
        {
            pCallBackList[port][i]();
        }
    }

    /* Seguridad: si quedó algún flag sin limpiar en ese puerto, limpiarlo para no colgar la ISR */
    if (pPortBase->ISFR != 0u)
    {
        pPortBase->ISFR = pPortBase->ISFR;
    }

    OSIntExit();    /* Obligatorio al salir: ejecuta cambio de contexto si despertó Task_Inputs */
}

/* Handlers de los 5 puertos listos para cualquier pinout de la FRDM-K64F o PCB propia */
void PORTA_IRQHandler(void) { dispatchPortIRQ(PA, PORTA); }
void PORTB_IRQHandler(void) { dispatchPortIRQ(PB, PORTB); }
void PORTC_IRQHandler(void) { dispatchPortIRQ(PC, PORTC); }
void PORTD_IRQHandler(void) { dispatchPortIRQ(PD, PORTD); }
void PORTE_IRQHandler(void) { dispatchPortIRQ(PE, PORTE); }

void setCallbacks(uint8_t port, pCallBack_t pCallBack, uint8_t interruptNum)
{
    if ((port < CANT_PUERTOS) && (interruptNum < MAX_INTERRUPT))
    {
        pCallBackList[port][interruptNum] = pCallBack;
    }
}

void init_nvic(uint8_t port)
{
    if (gpioInit(PIN_INTERRUPTION_FLAG))
    {
        gpioMode(PIN_INTERRUPTION_FLAG, OUTPUT);
    }

    switch (port)
    {
        case PA:
            NVIC_ClearPendingIRQ(PORTA_IRQn);
            NVIC_SetPriority(PORTA_IRQn, PORT_IRQ_DEFAULT_PRIO);
            NVIC_EnableIRQ(PORTA_IRQn);
            break;

        case PB:
            NVIC_ClearPendingIRQ(PORTB_IRQn);
            NVIC_SetPriority(PORTB_IRQn, PORT_IRQ_DEFAULT_PRIO);
            NVIC_EnableIRQ(PORTB_IRQn);
            break;

        case PC:
        default:
            NVIC_ClearPendingIRQ(PORTC_IRQn);
            NVIC_SetPriority(PORTC_IRQn, PORT_IRQ_DEFAULT_PRIO);
            NVIC_EnableIRQ(PORTC_IRQn);
            break;

        case PD:
            NVIC_ClearPendingIRQ(PORTD_IRQn);
            NVIC_SetPriority(PORTD_IRQn, PORT_IRQ_DEFAULT_PRIO);
            NVIC_EnableIRQ(PORTD_IRQn);
            break;

        case PE:
            NVIC_ClearPendingIRQ(PORTE_IRQn);
            NVIC_SetPriority(PORTE_IRQn, PORT_IRQ_DEFAULT_PRIO);
            NVIC_EnableIRQ(PORTE_IRQn);
            break;
    }
}
