#ifndef _CARD_H_
#define _CARD_H_

#include <stdbool.h>
#include <stdint.h>

/* Tiempo máximo permitido entre pulsos de reloj de una misma pasada (en ms / ticks) */
#define CARD_TIMEOUT_MS    500u

/* Callbacks inyectados desde App_Init() para mantener desacoplada la HAL */
typedef void     (*card_ready_cb_t)(void);
typedef uint32_t (*card_get_ticks_cb_t)(void);

/* Inicializa el lector y registra los callbacks de notificación y tiempo */
bool cardInit(card_ready_cb_t on_data_ready_cb, card_get_ticks_cb_t get_ticks_cb);

/* Devuelve true cuando hay una trama completa lista para decodificar */
bool cardAvailable(void);

/* Decodifica el buffer, verifica paridad/LRC y calcula el ID numérico */
void processCardData(void);

/* Copia el string del ID y devuelve su valor numérico */
uint32_t cardRead(char *pId);

#endif // _CARD_H_