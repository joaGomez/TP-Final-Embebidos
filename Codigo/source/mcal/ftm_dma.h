#ifndef FTM_DMA_H_
#define FTM_DMA_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Configura FTM0_CH0 (PTC1) en modo Edge-Aligned PWM + eDMA (canal 0).
 * @param mod_val Valor del registro MOD (define el período PWM, ej. 74 para 800 kHz a 60 MHz).
 * @return true si se inicializó correctamente.
 */
bool ftmDma_Init(uint16_t mod_val);

/**
 * @brief Lanza una transferencia eDMA de 16 bits desde RAM hacia FTM0->CONTROLS[0].CnV.
 * @param src_buf Puntero al buffer de duty cycles (uint16_t).
 * @param length  Cantidad de elementos a transferir.
 */
void ftmDma_StartTransfer(const uint16_t *src_buf, uint32_t length);

/**
 * @brief Indica si hay una transferencia DMA en curso.
 */
bool ftmDma_IsBusy(void);

void ftmDma_RegisterDoneCallback(void (*cb)(void));

#endif /* FTM_DMA_H_ */