#include "mcal/ftm_dma.h"
#include "MK64F12.h"
#include "hal/board.h"
#include <stddef.h>

#define DMA_CH 0u
#define PWM_CH 0u
#define REQUEST_CH 1u
#define REQUEST_COUNT 4u
#define PWM_MODE (FTM_CnSC_MSB_MASK | FTM_CnSC_ELSB_MASK)

static volatile bool s_dma_busy;
static void (*s_dma_done_cb)(void);

void ftmDma_RegisterDoneCallback(void (*cb)(void)) {
    s_dma_done_cb = cb;
}

/* Arranque y recuperación después de un timeout. Dejar DIN bajo. */
bool ftmDma_Init(uint16_t mod_val) {
    if (mod_val <= REQUEST_COUNT) return false;
    SIM->SCGC5 |= SIM_SCGC5_PORTC_MASK;
    SIM->SCGC6 |= SIM_SCGC6_FTM0_MASK | SIM_SCGC6_DMAMUX_MASK;
    SIM->SCGC7 |= SIM_SCGC7_DMA_MASK;

    NVIC_DisableIRQ(DMA0_IRQn);
    DMAMUX->CHCFG[DMA_CH] = 0;
    DMA0->CERQ = DMA_CH;
    FTM0->MODE = FTM_MODE_WPDIS_MASK;
    FTM0->SC = 0;
    if (DMA0->TCD[DMA_CH].CSR & DMA_CSR_ACTIVE_MASK) return false;
    DMA0->CINT = DMA_CH;
    DMA0->CERR = DMA_CH;
    DMA0->CDNE = DMA_CH;

    FTM0->CNTIN = 0;
    FTM0->CNT = 0;
    FTM0->MOD = mod_val;
    FTM0->CONTROLS[PWM_CH].CnSC = PWM_MODE;
    FTM0->CONTROLS[PWM_CH].CnV = 0;
    PORTC->PCR[PIN2NUM(PIN_MATRIX_DOUT)] = PORT_PCR_MUX(4u) | PORT_PCR_DSE_MASK;

    /* CH1 sin salida física. Su comparación temprana solicita la próxima
       muestra incluso cuando CH0 está al 0 % durante el reset de la matriz. */
    (void)FTM0->CONTROLS[REQUEST_CH].CnSC;
    FTM0->CONTROLS[REQUEST_CH].CnSC = PWM_MODE | FTM_CnSC_CHIE_MASK | FTM_CnSC_DMA_MASK;
    FTM0->CONTROLS[REQUEST_CH].CnV = REQUEST_COUNT;
    NVIC_SetPriority(DMA0_IRQn, 5u);
    NVIC_ClearPendingIRQ(DMA0_IRQn);
    s_dma_busy = false;
    NVIC_EnableIRQ(DMA0_IRQn);
    return true;
}

void ftmDma_StartTransfer(const uint32_t *src_buf, uint32_t length) {
    if (!src_buf || !length || length > 0x7fffu || s_dma_busy) return;

    s_dma_busy = true;
    FTM0->CNT = 0;
    FTM0->CONTROLS[REQUEST_CH].CnSC &= ~FTM_CnSC_CHF_MASK;
    DMA0->CDNE = DMA_CH;
    DMA0->TCD[DMA_CH].SADDR = (uint32_t)src_buf;
    DMA0->TCD[DMA_CH].SOFF = sizeof(*src_buf);
    DMA0->TCD[DMA_CH].ATTR = DMA_ATTR_SSIZE(2u) | DMA_ATTR_DSIZE(2u);
    DMA0->TCD[DMA_CH].NBYTES_MLNO = sizeof(*src_buf);
    DMA0->TCD[DMA_CH].SLAST = 0;
    DMA0->TCD[DMA_CH].DADDR = (uint32_t)&FTM0->CONTROLS[PWM_CH].CnV;
    DMA0->TCD[DMA_CH].DOFF = 0;
    DMA0->TCD[DMA_CH].DLAST_SGA = 0;
    DMA0->TCD[DMA_CH].CITER_ELINKNO = (uint16_t)length;
    DMA0->TCD[DMA_CH].BITER_ELINKNO = (uint16_t)length;
    DMA0->TCD[DMA_CH].CSR = DMA_CSR_DREQ_MASK | DMA_CSR_INTMAJOR_MASK;
    __DMB();
    DMA0->SERQ = DMA_CH;
    DMAMUX->CHCFG[DMA_CH] = DMAMUX_CHCFG_ENBL_MASK |
        DMAMUX_CHCFG_SOURCE(kDmaRequestMux0FTM0Channel1);
    FTM0->SC = FTM_SC_CLKS(1u);
}

bool ftmDma_IsBusy(void) {
    return s_dma_busy;
}

void DMA0_IRQHandler(void) {
    DMAMUX->CHCFG[DMA_CH] = 0;
    FTM0->SC = 0;
    DMA0->CINT = DMA_CH;
    FTM0->CONTROLS[PWM_CH].CnV = 0;
    s_dma_busy = false;
    if (s_dma_done_cb) s_dma_done_cb();
    __DSB();
}
