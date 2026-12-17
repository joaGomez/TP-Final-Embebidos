#include "mcal/ftm_dma.h"
#include "MK64F12.h"
#include <stddef.h>

/* =========================================================================
 * TODO: VERIFICAR PIN FÍSICO EN LA FRDM-K64F / PCB PROPIA
 *   Si se cambia el pin de datos de la matriz LED, actualizar:
 *     1. SIM->SCGC5 (PORTx) y PORTx->PCR[n] (ALT correspondiente al FTM)
 *     2. FTM_INST y FTM_CH
 *     3. DMAMUX_SRC_FTMx_CHy (ver tabla "DMA request sources" del Ref. Manual MK64F)
 *     4. DMA_CH y su interrupción DMAx_IRQn / DMAx_IRQHandler
 *
 *   Configuración actual:
 *     Pin:     PTC1 -> ALT4 = FTM0_CH0
 *     DMAMUX:  Source 20 = FTM0_CH0
 *     eDMA:    Canal 0
 * ========================================================================= */
#define FTM_INST            FTM0
#define FTM_CH              3u          // Antes era 0u
#define DMA_CH              0u
#define DMAMUX_SRC_FTM0_CH3 23u         // Antes era 20u (FTM0_CH0)

static volatile bool s_dma_busy = false;

bool ftmDma_Init(uint16_t mod_val) {
    /* 1. Habilitar clocks: PORTC, FTM0, DMAMUX y eDMA */
    SIM->SCGC5 |= SIM_SCGC5_PORTC_MASK;
    SIM->SCGC6 |= SIM_SCGC6_FTM0_MASK | SIM_SCGC6_DMAMUX_MASK;
    SIM->SCGC7 |= SIM_SCGC7_DMA_MASK;

    /* 2. Configurar PTC1 como ALT4 (FTM0_CH0) */
    PORTC->PCR[4] = PORT_PCR_MUX(4u);   // PTC4 -> ALT4 = FTM0_CH3

    /* 3. Configurar FTM0 en modo Edge-Aligned PWM (High-true) */
    FTM_INST->MODE = FTM_MODE_WPDIS_MASK;   // Deshabilitar protección de escritura
    FTM_INST->SC   = 0u;                    // Detener timer antes de configurar
    FTM_INST->CNT  = 0u;
    FTM_INST->MOD  = mod_val;

    /* MSB=1, ELSB=1 (Edge-aligned PWM, high-true), CHIE=1 + DMA=1 para pedido eDMA */
    FTM_INST->CONTROLS[FTM_CH].CnSC = FTM_CnSC_MSB_MASK  |
                                      FTM_CnSC_ELSB_MASK |
                                      FTM_CnSC_CHIE_MASK |
                                      FTM_CnSC_DMA_MASK;
    FTM_INST->CONTROLS[FTM_CH].CnV  = 0u;

    /* 4. Configurar DMAMUX0 Canal 0 -> FTM0_CH0 */
    DMAMUX->CHCFG[DMA_CH] = 0u;
    DMAMUX->CHCFG[DMA_CH] = DMAMUX_CHCFG_ENBL_MASK | DMAMUX_CHCFG_SOURCE(DMAMUX_SRC_FTM0_CH3);

    /* 5. Habilitar interrupción de fin de transferencia eDMA (Major Loop Complete) */
    NVIC_ClearPendingIRQ(DMA0_IRQn);
    NVIC_EnableIRQ(DMA0_IRQn);

    s_dma_busy = false;
    return true;
}

void ftmDma_StartTransfer(const uint16_t *src_buf, uint32_t length) {
    if ((src_buf == NULL) || (length == 0u) || s_dma_busy) {
        return;
    }

    s_dma_busy = true;

    /* Asegurar timer detenido y contador limpio */
    FTM_INST->SC  = 0u;
    FTM_INST->CNT = 0u;

    /* Configurar TCD del canal eDMA 0: RAM (uint16_t[]) -> FTM0->CONTROLS[0].CnV */
    DMA0->TCD[DMA_CH].SADDR     = (uint32_t)src_buf;
    DMA0->TCD[DMA_CH].SOFF      = (int16_t)sizeof(uint16_t);    // Avanza 2 bytes por muestra
    DMA0->TCD[DMA_CH].ATTR      = DMA_ATTR_SSIZE(1u) |          // Source: 16 bits
                                  DMA_ATTR_DSIZE(1u);           // Dest:   16 bits
    DMA0->TCD[DMA_CH].NBYTES_MLNO = sizeof(uint16_t);           // 2 bytes por request de FTM
    DMA0->TCD[DMA_CH].SLAST     = -((int32_t)(length * sizeof(uint16_t)));

    DMA0->TCD[DMA_CH].DADDR     = (uint32_t)&(FTM_INST->CONTROLS[FTM_CH].CnV);
    DMA0->TCD[DMA_CH].DOFF      = 0;                            // Destino fijo (registro CnV)
    DMA0->TCD[DMA_CH].DLAST_SGA = 0;

    DMA0->TCD[DMA_CH].CITER_ELINKNO = (uint16_t)length;
    DMA0->TCD[DMA_CH].BITER_ELINKNO = (uint16_t)length;

    /* Auto-disable request al terminar + IRQ al completar el Major Loop */
    DMA0->TCD[DMA_CH].CSR = DMA_CSR_DREQ_MASK | DMA_CSR_INTMAJOR_MASK;

    /* Habilitar request hardware para el canal 0 */
    DMA0->ERQ |= (1u << DMA_CH);

    /* Arrancar FTM0 usando System Clock / Bus Clock (CLKS = 1, PS = 0 -> prescaler 1) */
    FTM_INST->SC = FTM_SC_CLKS(1u) | FTM_SC_PS(0u);
}

bool ftmDma_IsBusy(void) {
    return s_dma_busy;
}

/* =========================================================================
 * ISR DE FIN DE TRANSFERENCIA eDMA (Canal 0)
 * ========================================================================= */
void DMA0_IRQHandler(void) {
    /* Limpiar flag de interrupción del canal 0 */
    DMA0->CINT = DMA_CINT_CINT(DMA_CH);

    /* Detener FTM0 y dejar salida PWM en 0 (reset limpio para WS2812B) */
    FTM_INST->SC = 0u;
    FTM_INST->CONTROLS[FTM_CH].CnV = 0u;

    s_dma_busy = false;
}