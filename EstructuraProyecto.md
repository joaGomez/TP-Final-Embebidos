# Estructura del Proyecto — Sistema de Control de Acceso (MK64F + Micrium uC/OS-III)

Este documento resume la arquitectura de software, la organización por capas, los hilos de ejecución (*threads*), los mecanismos de sincronización y comunicación (**Mutex + Semáforos + Message Queue**) y el flujo de control del Trabajo Práctico Final.

---

## 1. Arquitectura General por Capas (`SDK` $\to$ `mcal` $\to$ `hal` $\to$ `app`)

El proyecto mantiene una separación estricta de responsabilidades entre hardware y lógica de aplicación, permitiendo desarrollar y depurar primero sobre la placa **FRDM-K64F** y luego migrar sin cambios lógicos a la PCB propia con el microcontrolador **MK64FN1M0VLL12** (LQFP-100, 66 pines de I/O).

| Carpeta / Capa | Archivos principales | Responsabilidad |
| :--- | :--- | :--- |
| **`SDK/startup/`** | `main.c`<br>`startup_mk64f12.c` | Inicialización mínima de hardware (`hw_Init()`), arranque del kernel (`OSInit()`, `App_Init()`, `OSStart()`), y redirección de vectores `SysTick_Handler` y `PendSV_Handler` hacia Micrium $\mu\text{C/OS-III}$. |
| **`source/mcal/`** | `gpio.c` / `gpio.h`<br>`ftm_dma.c` / `ftm_dma.h` | Abstracción de periféricos internos del MK64F (`PORTx->PCR[n]`, `bothEdgesIRQC`, pull-ups, filtros pasivos, `PORTx_IRQHandler`). `ftm_dma.c` configura **`FTM0_CH0` (`PTC1`, `ALT4`)** + **`FTM0_CH1` interno para DMAMUX 21** + **`eDMA` Canal `0`**, con interrupción `DMA0_IRQHandler` al completar el *Major Loop*. |
| **`source/hal/`** | `board.h`<br>`card.c` / `card.h`<br>`wheel.c` / `wheel.h`<br>`display.c` / `display.h`<br>`led_matrix.c` / `led_matrix.h` | Drivers de dispositivos externos: lector de banda magnética, encoder rotativo (cola de 16 gestos), display de 7 segmentos por GPIO y decodificador (refrescado desde `OS_AppTimeTickHookPtr` vía `displayTick()` cada 1 ms, sin usar `mcal/SysTick.c`) y matriz LED $8\times8$ WS2812B vía DMA (`s_framebuffer[64]` por filas lineales y `s_dma_pwm_buf[1792]` en orden GRB). |
| **`source/app/`** | `App.c` / `App.h`<br>`app_types.h`<br>`user.c` / `user.h`<br>`id_input.c` / `pass_input.c`<br>`display_intensity.c` | Orquestación de **3 threads**, estructura de estado global compartida (`g_app`), exclusión mutua (`OS_MUTEX`), semáforos (`OS_SEM`), **Message Queue (`OS_Q`)** con pool estático circular (`DisplayMsgPool`), registro de `OS_AppTimeTickHookPtr`, máquina de estados y base de datos de usuarios con asignación de pisos. |
| **`source/os_cfg/`** | `os_cfg.h`<br>`cpu_cfg.h` | Configuración del kernel Micrium $\mu\text{C/OS-III}$ (`OS_CFG_MUTEX_EN = 1u`, `OS_CFG_SEM_EN = 1u`, `OS_CFG_TASK_SEM_EN = 1u`, `OS_CFG_Q_EN = 1u`, `OS_CFG_APP_HOOKS_EN = 1u`). |

> **Nota sobre `App_Run()` y `SysTick.c`:** A diferencia del diseño secuencial del TP1, `App_Run()` desaparece y `mcal/SysTick.c` queda excluido del build para evitar conflicto de `SysTick_Handler` con el kernel. Una vez invocado `OSStart(&err)` en `main.c`, el *Scheduler* de Micrium administra de forma concurrente los bucles `while (DEF_ON)` de cada *thread* y ejecuta `displayTick()` desde el Tick Hook.

---

## 2. Threads del Sistema (Capa `app`)

El sistema se divide en **3 hilos de ejecución** con pilas (`CPU_STK`) y bloques de control (`OS_TCB`) privados. En $\mu\text{C/OS-III}$, un número menor indica **mayor prioridad**.

| Thread | Prioridad | Stack (`CPU_STK`) | Rol y Responsabilidad | Mecanismo de Activación (Cero Polling) |
| :--- | :---: | :---: | :--- | :--- |
| **1. `Task_Inputs`**<br>*(Adquisición de Eventos)* | **Alta (`4u`)** | `256u` (1 KB) | Decodifica la tarjeta y publica el resultado en `g_app` bajo mutex. | Espera una notificación de la ISR del lector en `OSTaskSemPend(0u, ...)`. |
| **2. `Task_AccessCtrl`**<br>*(Lógica Principal / FSM)* | **Media (`5u`)** | `512u` (2 KB) | Ejecuta la FSM de control de acceso, valida ID (manual o atajo por tarjeta magnética) y PIN contra `userDataset[]`, bloquea usuarios tras 3 intentos fallidos, incrementa `floor_counts[floor]` y gestiona el display de 7 segmentos y LEDs del pestillo. | Duerme en `OSSemPend(&AccessWakeSem, timeout)` usando timeouts nativos del RTOS (`0u` en reposo, `15 s` inactividad, `5 s` puerta abierta, `3 s` carteles). |
| **3. `Task_Display`**<br>*(Matriz LED vía DMA)* | **Media-Baja (`6u`)** | `256u` (1 KB) | Recibe comandos tipados (`display_msg_t`) desde `Task_AccessCtrl` y dispara la actualización de la matriz LED mediante DMA sin bloquear la interfaz de usuario. | Duerme en `OSQPend(&DisplayQueue, 0u, ...)` (0% CPU hasta recibir un mensaje nuevo). |

---

## 3. Sincronización y Comunicación (`Mutex` + `Semáforos` + `Message Queue`)

Cada primitiva del RTOS cumple un rol específico para evitar condiciones de carrera y fragmentación de memoria:

1. **Exclusión Mutua (`AppDataMutex` — `OS_MUTEX`):**
   - Protege toda lectura y escritura sobre `g_app` entre `Task_Inputs` y `Task_AccessCtrl`, con herencia de prioridades (*Priority Inheritance*) automática en $\mu\text{C/OS-III}$.
   - **Regla de sección crítica ultracorta:** Se bloquea con `App_LockData()`, se copian o actualizan los campos necesarios en variables locales y se libera inmediatamente con `App_UnlockData()` antes de decodificar tramas o llamar a drivers.
   - **Prohibición en ISRs:** Nunca se llama a un Mutex desde una interrupción de hardware.
2. **Semáforo Nativo de Tarea (`OSTaskSemPost` / `OSTaskSemPend`):**
   - El lector despierta a `Task_Inputs` mediante `App_NotifyInputFromISR`.
   - El encoder procesa A y B en PORTB. PORTD reinicia el antirrebote de 20 ms y `wheelTick()` resuelve el pulsador desde el tick de 1 ms.
3. **Semáforo de Despertar (`AccessWakeSem` — `OS_SEM`):**
   - `Task_Inputs` notifica cada tarjeta y `App_NotifyWheelFromISR` notifica cada gesto encolado. `Task_AccessCtrl` extrae los gestos en orden con `readWheel()`.
4. **Message Queue (`DisplayQueue` — `OS_Q` + Pool Estático Circular):**
   - Comunica exclusivamente a `Task_AccessCtrl` $\to$ `Task_Display` mediante mensajes `display_msg_t` (`DISP_MSG_INIT`, `DISP_MSG_FLOOR_UPDATE`, `DISP_MSG_RESET_COUNTS`, `DISP_MSG_ACCESS_DENIED`).
   - Utiliza un arreglo circular estático `DisplayMsgPool[DISPLAY_Q_SIZE]` (`DISPLAY_Q_SIZE = 8u`) para pasar punteros válidos con `OSQPost()` sin memoria dinámica (`malloc`).

---

## 4. Estados y Timeouts de `Task_AccessCtrl` (`app_state_t`)

| Estado | Timeout (`OSSemPend`) | Comportamiento principal |
| :--- | :---: | :--- |
| **`APP_STATE_INITIAL`** | `0u` (Infinito) | Reposo (LED `BLUE`). Acepta tarjeta magnética, `CLICK` (ingreso manual de ID) o `DOUBLECLICK` (ajuste de intensidad). |
| **`APP_STATE_INPUT_ID`** | `15000u` (15 s) | Ingreso de ID de 8 dígitos por encoder (`handleIdInput`) o atajo directo por tarjeta magnética. |
| **`APP_STATE_INPUT_PASS`** | `15000u` (15 s) | Ingreso de PIN de 4 o 5 dígitos (`handlePassInput`). Con PIN válido, alterna entrada y salida por usuario y notifica a la matriz. Un piso lleno admite salidas. |
| **`APP_STATE_DOOR_OPEN`** | `5000u` (5 s) | Pestillo activo (LED `GREEN` + LEDs display 0 y 2). `DOUBLECLICK` dentro de los 5 s habilita `APP_STATE_CHANGE_PASS`. |
| **`APP_STATE_CHANGE_PASS`** | `15000u` (15 s) | Permite actualizar la clave del usuario activo mediante `changePass()`. |
| **`APP_STATE_DISPLAY_INTENSITY`** | `15000u` (15 s) | Ajuste de brillo del display de 7 segmentos (`handleDisplayIntensity`). |
| **`APP_STATE_SHOW_MSG`** | `3000u` (3 s) | Muestra carteles temporales (`CARD ERROR`, `INVALID ID`, `BAD PASS`, `ID BLOCKED`, `PASS CHANGED`) e ignora entradas hasta vencer. |

---

## 5. Gestión de Usuarios y Pisos (`app/user.h` y `user.c`)

- **`NUM_FLOORS = 3u`** con constantes simbólicas alineadas a los índices del array `floor_counts[NUM_FLOORS]`:
  - `FLOOR_1` = `0u` (Piso 1)
  - `FLOOR_2` = `1u` (Piso 2)
  - `FLOOR_3` = `2u` (Piso 3)
- **`user_t`** incorpora el campo `uint8_t floor;`.
- **`userDataset[MAX_USERS]`** (`MAX_USERS = 10`) incluye **9 usuarios pregrabados** distribuidos en los 3 pisos (3 usuarios por piso).
- **Seguridad:** Bloqueo por usuario tras `MAX_FAILED_ATTEMPTS = 3u` intentos fallidos consecutivos.

---

## 6. Matriz LED WS2812B por DMA (`hal/led_matrix.c` + `mcal/ftm_dma.c`)

- El bus de 50 MHz y MOD = 61 dan 1,24 µs por bit. El pulso alto dura 0,40 µs para cero y 0,80 µs para uno.
- La matriz se recorre desde la esquina inferior izquierda, de izquierda a derecha en todas las filas. Las columnas 1–2, 3–4 y 5–6 corresponden a los pisos 1, 2 y 3. De abajo hacia arriba, el piso 1 usa verde, amarillo, rojo y blanco. El piso 2 usa azul, amarillo, azul y blanco. El piso 3 usa rojo, magenta, azul y blanco. Cada ingreso agrega un bloque de 2×2. La fila inferior se enciende al ingresar y la superior 500 ms después. Al salir se apaga el bloque superior de inmediato. Solo espera la tarea de la matriz. Dos LEDs amarillos en la base de las columnas 7 y 8 indican encendido desde el arranque.
- El buffer de 1792 palabras de 32 bits contiene 1536 bits de color GRB y 256 períodos en bajo para reset. FTM0_CH1 solicita una palabra por período mediante DMAMUX 21. DMA0 la escribe en C0V y FTM0_CH0 genera la señal en PTC1.
- La tarea de acceso envía el mensaje inicial después del arranque de Micrium. La tarea de visualización espera el semáforo de fin de DMA tras cada envío. Si el DMA sigue ocupado al vencer 50 ms, enciende el LED rojo y reinicializa el controlador.
- Para aislar la matriz del control de acceso, compilar desde `Codigo/Debug` con `make -f ../tests/matrix/Makefile` después del build normal. El ejecutable `matrix-test.axf` prueba el mismo bloque del piso 2 durante dos segundos por etapa (R020, G020, B020, B064, B255, RB20, RB64 y blanco 8888). Luego simula 12 ingresos alternando los pisos y muestra el piso y el número de ocupante en el display (por ejemplo, P2-3). El LED verde de la placa indica que terminó la transferencia, sin confirmar la recepción en DIN.

---

## 7. Diagrama de Flujo de Datos y Control

```text
[Hardware: Lector de tarjeta]
       │  (Flancos por interrupción PORTx_IRQHandler -> Callback)
       ▼
  OSTaskSemPost(&TaskInputsTCB)
       │
       ▼
[Thread 1: Task_Inputs (Prio 4)]
       │  (Espera bloqueante sin timeout)
       │  (Decodifica la tarjeta)
       │  (App_LockData -> escribe en g_app -> App_UnlockData)
       │
       ▼
  OSSemPost(&AccessWakeSem) ← Encoder (PORTB / PORTD + SysTick, cola de 16 gestos)
       │
       ▼
[Thread 2: Task_AccessCtrl (Prio 5)]
       │  (App_LockData -> lee y limpia entradas -> App_UnlockData)
       │  (FSM: Valida ID + PIN + Bloqueo -> Controla display 7-seg y pestillo 5s)
       │  (Si acceso OK: App_LockData -> floor_counts[floor]++ -> App_UnlockData)
       ▼
  OSQPost(&DisplayQueue, &DisplayMsgPool[idx])
       │
       ▼
[Thread 3: Task_Display (Prio 6)]
       │  (OSQPend bloqueante 0% CPU -> recibe display_msg_t)
       ▼
[HAL: led_matrix.c]  (s_framebuffer[64] -> GRB -> s_dma_pwm_buf[1792])
       │
       ▼
[MCAL: ftm_dma.c]  (FTM0_CH1 -> DMAMUX 21 -> DMA0 -> FTM0_CH0/PTC1)
       │
       ▼
[Matriz LED 8x8 WS2812B]
