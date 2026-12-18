/***************************************************************************//**
  @file     board.h
  @brief    Board management
  @author   Nicolás Magliola
 ******************************************************************************/

#ifndef _BOARD_H_
#define _BOARD_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/
#include <stdbool.h>
#include <stdint.h>

#include "mcal/gpio.h"
#include "mcal/ftm_dma.h"

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

/***** BOARD defines **********************************************************/

// LEDs de debug, activos en bajo
#define PIN_LED_RED       PORTNUM2PIN(PB, 22)
#define PIN_LED_GREEN     PORTNUM2PIN(PE, 26)
#define PIN_LED_BLUE      PORTNUM2PIN(PB, 21)
#define LED_ACTIVE        LOW

// ENC1: OutA, OutB y SW
#define PIN_RCHA          PORTNUM2PIN(PB, 2)
#define PIN_RCHB          PORTNUM2PIN(PB, 3)
#define PIN_RCHD          PORTNUM2PIN(PD, 1)

// P3: lector de tarjetas
#define PIN_CARD_CLOCK    PORTNUM2PIN(PC, 11)
#define PIN_CARD_DATA     PORTNUM2PIN(PB, 11)
#define PIN_ENABLE_DATA   PORTNUM2PIN(PC, 10)

// P2: Dout hacia J2, FTM0_CH0 (ALT4)
#define PIN_MATRIX_DOUT   PORTNUM2PIN(PC, 1)

// Segmentos activos en alto y selector binario SN74HC139
#define PIN_SEG_A         PORTNUM2PIN(PC, 5)
#define PIN_SEG_B         PORTNUM2PIN(PC, 7)
#define PIN_SEG_C         PORTNUM2PIN(PC, 0)
#define PIN_SEG_D         PORTNUM2PIN(PB, 23)
#define PIN_SEG_E         PORTNUM2PIN(PC, 8)
#define PIN_SEG_F         PORTNUM2PIN(PB, 9)
#define PIN_SEG_G         PORTNUM2PIN(PC, 17)
#define PIN_SEG_DP        PORTNUM2PIN(PC, 16)
#define PIN_SEL0          PORTNUM2PIN(PD, 2)
#define PIN_SEL1          PORTNUM2PIN(PD, 0)

#endif // _BOARD_H_
