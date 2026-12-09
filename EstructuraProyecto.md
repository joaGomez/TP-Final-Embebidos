
| Thread | Prioridad | Rol y Responsabilidad | Activación |
| --- | --- | --- | --- |
| 1. `Task_Inputs` *(Adquisición de Eventos)* | Alta (`4u`) | Procesa las señales físicas del usuario: decodifica los bits de la tarjeta magnética (Clock + Data + Enable) y los giros/pulsaciones del encoder rotativo. | Duerme en `OSSemPend` (o `OSFlagPend`). Las interrupciones de hardware (`PORTx_IRQHandler`) capturan los flancos y despiertan esta tarea. |
| 2. `Task_AccessCtrl` *(Lógica Principal / FSM)* | Media (`5u`) | Es el cerebro del sistema (tu antiguo `App.c`). Recibe eventos limpios ("Tarjeta leída: ID 1234", "Encoder giró derecha", "Enter"), valida ID y PIN contra la base de usuarios y decide si abre la puerta o deniega acceso. | Duerme en `OSTaskQPend` (esperando eventos desde `Task_Inputs` o timeouts de sesión). |
| 3. `Task_Display` *(Visualización / Matriz LED)* | Media-Baja (`6u`) | Controla el refresco visual (los 7 segmentos o la matriz LED $8\times8$ WS2812B por DMA), animaciones de estado (puerta abierta, error, ingreso de dígitos) y brillo. | Duerme en `OSTaskQPend` con timeout (para animaciones periódicas) esperando órdenes visuales desde `Task_AccessCtrl`. |

*(Nota: Si agregamos comunicación serie/UART hacia una PC para auditar accesos o dar de alta usuarios, puedes sumar un 4.º thread `Task_Comm` de prioridad `7u`)*.

### Cómo intercomunicarlos gastando la menor memoria posible

Para minimizar el consumo de RAM y evitar variables globales compartidas, $\mu\text{C/OS-III}$ ofrece mecanismos nativos muy livianos:

#### A. De Interrupciones (ISRs) $\to$ `Task_Inputs`: Task Semaphore (`OSTaskSemPost`)

* Por qué ahorra memoria: En lugar de declarar objetos `OS_SEM` separados en RAM, cada `OS_TCB` de Micrium ya trae un semáforo interno embebido. La ISR de la tarjeta magnética o del encoder captura el estado del pin en un buffer circular rápido y llama a `OSTaskSemPost(&TaskInputsTCB, ...)` para despertar a `Task_Inputs` sin gastar un solo byte extra.

#### B. De `Task_Inputs` $\to$ `Task_AccessCtrl`: Task Message Queue (`OSTaskQPost` / `OSTaskQPend`)

* Por qué ahorra memoria y es más limpio: Al igual que con los semáforos, cada `OS_TCB` en $\mu\text{C/OS-III}$ incluye su propia cola de mensajes nativa (solo tienes que pasarle un tamaño de cola, ej. `10u`, en el parámetro `q_size` de `OSTaskCreate()`).
* Qué viaja por aquí: Un mensaje compacto de 32 bits empaquetado (por ejemplo, 1 byte para el tipo de evento y 3 bytes para el dato):
* `EVT_CARD_ID` + número de tarjeta.
* `EVT_ENCODER_STEP` + dirección (`+1` / `-1`).
* `EVT_ENCODER_BTN` + pulsación corta o larga.


* Ventaja clave: Si el usuario gira rápido el encoder o pasa la tarjeta mientras `Task_AccessCtrl` está ocupada, los eventos quedan encolados en orden FIFO y nunca se pierde ninguno.

#### C. De `Task_AccessCtrl` $\to$ `Task_Display`: Task Message Queue (`OSTaskQPost`)

* Qué viaja por aquí: Únicamente órdenes de alto nivel (qué mostrar, no cómo dibujarlo):
* `VIS_IDLE` (esperando tarjeta)
* `VIS_ENTER_PIN` + cantidad de dígitos ingresados (`*`, ``, `*`)
* `VIS_ACCESS_GRANTED` + número de piso asignado
* `VIS_ACCESS_DENIED`
* `VIS_SET_BRIGHTNESS` + nivel de intensidad


* Desacoplamiento total: `Task_AccessCtrl` no sabe si estás usando los displays de 7 segmentos del TP1 o la matriz LED $8\times8$ WS2812B con DMA; solo envía el comando visual y sigue con su lógica.

---

### 4. Diagrama del flujo completo (Cero Polling)

```text
[Hardware: Lector Tarjeta / Encoder]
       │  (Flancos por interrupción PORTx_IRQHandler)
       ▼
  OSTaskSemPost()  ──►  [Thread 1: Task_Inputs (Prio 4)]
                              │  (Decodifica trama / filtra rebote)
                              ▼
                         OSTaskQPost()  ──►  [Thread 2: Task_AccessCtrl (Prio 5)]
                                                  │  (FSM: Valida ID + PIN + Piso)
                                                  ▼
                                             OSTaskQPost()  ──►  [Thread 3: Task_Display (Prio 6)]
                                                                      │
                                                                      ▼
                                                                 [DMA -> Matriz LED / Display]

```
### Estructura para los mensajes

```c
/* app_events.h — Contrato de comunicación entre threads */
#ifndef APP_EVENTS_H_
#define APP_EVENTS_H_

#include <stdint.h>

/* Tipos de eventos desde Task_Inputs -> Task_AccessCtrl */
typedef enum {
    EVT_NONE = 0,
    EVT_CARD_SWIPED,        // Dato: ID numérico de la tarjeta (hasta 24 bits)
    EVT_CARD_READ_ERROR,    // Dato: 0 (error de paridad/LRC en lectura)
    EVT_ENC_ROTATE,         // Dato: +1 (derecha) o -1 (izquierda)
    EVT_ENC_BTN_SHORT,      // Dato: 0 (confirmar / Enter)
    EVT_ENC_BTN_LONG        // Dato: 0 (cancelar / borrar / menú)
} input_evt_type_t;

/* Comandos visuales desde Task_AccessCtrl -> Task_Display */
typedef enum {
    VIS_CMD_IDLE = 0,       // Mostrar estado en espera
    VIS_CMD_SHOW_DIGITS,    // Dato: cantidad de dígitos o valor a mostrar
    VIS_CMD_ACCESS_OK,      // Dato: número de piso asignado (1, 2, 3...)
    VIS_CMD_ACCESS_DENIED,  // Dato: 0 (animación de error / cruz roja)
    VIS_CMD_SET_BRIGHTNESS  // Dato: nivel de intensidad
} vis_cmd_type_t;

/* Unión de 32 bits: ocupa exactamente lo mismo que un void* */
typedef union {
    void *as_ptr;           // Para pasar directo a OSTaskQPost / OSTaskQPend
    struct {
        uint8_t  type;      // 8 bits para el tipo de evento o comando
        int32_t  value : 24;// 24 bits con signo para el dato (ID tarjeta, +1/-1, piso)
    } field;
} app_msg_t;

#endif /* APP_EVENTS_H_ */
```

