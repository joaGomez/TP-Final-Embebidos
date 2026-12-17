# Estructura del Proyecto — Sistema de Control de Acceso (MK64F + Micrium uC/OS-III)

Este documento resume la arquitectura de software, la organización por capas, los hilos de ejecución (*threads*), los mecanismos de sincronización y comunicación (**Mutex + Semáforos + Message Queue**) y el flujo de control del Trabajo Práctico Final.

---

## 1. Arquitectura General por Capas (`SDK` $\to$ `mcal` $\to$ `hal` $\to$ `app`)

El proyecto mantiene una separación estricta de responsabilidades entre hardware y lógica de aplicación, permitiendo desarrollar y depurar primero sobre la placa **FRDM-K64F** y luego migrar sin cambios lógicos a la PCB propia con el microcontrolador **MK64FN1M0VLL12** (LQFP-100, 66 pines de I/O).

| Carpeta / Capa | Archivos principales | Responsabilidad |
| :--- | :--- | :--- |
| **`SDK/startup/`** | `main.c`<br>`startup_mk64f12.c` | Inicialización mínima de hardware (`hw_Init()`), arranque del kernel (`OSInit()`, `App_Init()`, `OSStart()`), y redirección de vectores `SysTick_Handler` y `PendSV_Handler` hacia Micrium $\mu\text{C/OS-III}$. |
| **`source/mcal/`** | `gpio.c` / `gpio.h`<br>`ftm_dma.c` / `ftm_dma.h` | Abstracción de periféricos internos del MK64F (`PORTx->PCR[n]`, `bothEdgesIRQC`, pull-ups, filtros pasivos, `PORTx_IRQHandler`). `ftm_dma.c` configura **`FTM0_CH0` (`PTC1`, `ALT4`)** + **`DMAMUX` source `20`** + **`eDMA` Canal `0`**, con interrupción `DMA0_IRQHandler` al completar el *Major Loop*. |
| **`source/hal/`** | `board_pins.h`<br>`card.c` / `card.h`<br>`wheel.c` / `wheel.h`<br>`display.c` / `display.h`<br>`led_matrix.c` / `led_matrix.h` | Drivers de dispositivos externos: lector de banda magnética, encoder rotativo (`evtQueue[8]`), display de 7 segmentos por shift-registers (refrescado desde `OS_AppTimeTickHookPtr` vía `displayTick()` cada 1 ms, sin usar `mcal/SysTick.c`) y matriz LED $8\times8$ WS2812B vía DMA (`s_framebuffer[64]` en zig-zag y `s_dma_pwm_buf[1586]` en orden GRB). |
| **`source/app/`** | `App.c` / `App.h`<br>`app_types.h`<br>`user.c` / `user.h`<br>`id_input.c` / `pass_input.c`<br>`display_intensity.c` | Orquestación de **3 threads**, estructura de estado global compartida (`g_app`), exclusión mutua (`OS_MUTEX`), semáforos (`OS_SEM`), **Message Queue (`OS_Q`)** con pool estático circular (`DisplayMsgPool`), registro de `OS_AppTimeTickHookPtr`, máquina de estados y base de datos de usuarios con asignación de pisos. |
| **`source/os_cfg/`** | `os_cfg.h`<br>`cpu_cfg.h` | Configuración del kernel Micrium $\mu\text{C/OS-III}$ (`OS_CFG_MUTEX_EN = 1u`, `OS_CFG_SEM_EN = 1u`, `OS_CFG_TASK_SEM_EN = 1u`, `OS_CFG_Q_EN = 1u`, `OS_CFG_APP_HOOKS_EN = 1u`). |

> **Nota sobre `App_Run()` y `SysTick.c`:** A diferencia del diseño secuencial del TP1, `App_Run()` desaparece y `mcal/SysTick.c` queda excluido del build para evitar conflicto de `SysTick_Handler` con el kernel. Una vez invocado `OSStart(&err)` en `main.c`, el *Scheduler* de Micrium administra de forma concurrente los bucles `while (DEF_ON)` de cada *thread* y ejecuta `displayTick()` desde el Tick Hook.

---

## 2. Threads del Sistema (Capa `app`)

El sistema se divide en **3 hilos de ejecución** con pilas (`CPU_STK`) y bloques de control (`OS_TCB`) privados. En $\mu\text{C/OS-III}$, un número menor indica **mayor prioridad**.

| Thread | Prioridad | Stack (`CPU_STK`) | Rol y Responsabilidad | Mecanismo de Activación (Cero Polling) |
| :--- | :---: | :---: | :--- | :--- |
| **1. `Task_Inputs`**<br>*(Adquisición de Eventos)* | **Alta (`4u`)** | `256u` (1 KB) | Decodifica tramas de la tarjeta magnética (`card.c`) y extrae de a un gesto por ciclo del encoder (`wheel.c`). Vuelca los resultados en `g_app` bajo Mutex. Si quedan eventos en `evtQueue`, cede 1 tick (`OSTimeDly(1)`) y hace auto-aviso si `SemCtr == 0u`. | Duerme en `OSTaskSemPend(wheelGetPendingTimeoutMs(), ...)` (`0u` en reposo; ventana de doble clic si hay un 1er clic pendiente). Las ISRs llaman a `App_NotifyInputFromISR()`. |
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
   - Conecta las interrupciones de hardware (`cardHandler` y `wheelHandler` vía *callback*) con `Task_Inputs` sin reservar un `OS_SEM` extra en RAM.
   - También permite el cierre automático de la ventana de doble clic (`OS_ERR_TIMEOUT`) y el auto-aviso tras `OSTimeDly(1)` cuando `evtQueue` aún conserva eventos.
3. **Semáforo de Despertar (`AccessWakeSem` — `OS_SEM`):**
   - Iniciado en `0u`: `Task_Inputs` lo postea tras escribir un evento nuevo de tarjeta o encoder en `g_app` para despertar inmediatamente a `Task_AccessCtrl`.
4. **Message Queue (`DisplayQueue` — `OS_Q` + Pool Estático Circular):**
   - Comunica exclusivamente a `Task_AccessCtrl` $\to$ `Task_Display` mediante mensajes `display_msg_t` (`DISP_MSG_INIT`, `DISP_MSG_FLOOR_UPDATE`, `DISP_MSG_RESET_COUNTS`, `DISP_MSG_ACCESS_DENIED`).
   - Utiliza un arreglo circular estático `DisplayMsgPool[DISPLAY_Q_SIZE]` (`DISPLAY_Q_SIZE = 8u`) para pasar punteros válidos con `OSQPost()` sin memoria dinámica (`malloc`).

---

## 4. Estados y Timeouts de `Task_AccessCtrl` (`app_state_t`)

| Estado | Timeout (`OSSemPend`) | Comportamiento principal |
| :--- | :---: | :--- |
| **`APP_STATE_INITIAL`** | `0u` (Infinito) | Reposo (LED `BLUE`). Acepta tarjeta magnética, `CLICK` (ingreso manual de ID) o `DOUBLECLICK` (ajuste de intensidad). |
| **`APP_STATE_INPUT_ID`** | `15000u` (15 s) | Ingreso de ID de 8 dígitos por encoder (`handleIdInput`) o atajo directo por tarjeta magnética. |
| **`APP_STATE_INPUT_PASS`** | `15000u` (15 s) | Ingreso de PIN de 4 o 5 dígitos (`handlePassInput`). Al validar OK: abre pestillo, incrementa `floor_counts[floor]` y envía `DISP_MSG_FLOOR_UPDATE` a `DisplayQueue`. |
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

- **Clock y tiempos (`led_matrix.c`):** `FTM0` con `CLKS(1)` utiliza el **System/Bus Clock** (50 MHz si el Core está en 100 MHz; 60 MHz si está en 120 MHz), parametrizado con `#define FTM_CLK_HZ` para calcular automáticamente `MOD`, `T0H` ($\approx 0.35\,\mu\text{s}$) y `T1H` ($\approx 0.80\,\mu\text{s}$) a 800 kHz.
- **Buffers estáticos en RAM:**
  - `s_framebuffer[64]` (`rgb_t`): almacenamiento de píxeles con mapeo zig-zag (serpentina).
  - `s_dma_pwm_buf[1586]` (`uint16_t`): codificación en orden **GRB** (`64 × 24` bits + `50` slots en `0` para el pulso de RESET $> 50\,\mu\text{s}$).
- **Periférico (`ftm_dma.c`):** `PTC1` (`ALT4`, `FTM0_CH0`) $\to$ `DMAMUX` source `20` $\to$ `eDMA` Canal `0`. Al completar los 1586 pulsos, `DMA0_IRQHandler` apaga `FTM0`, deja `CnV = 0` y libera `s_dma_busy`.

---

## 7. Diagrama de Flujo de Datos y Control

```text
[Hardware: Lector Tarjeta / Encoder]
       │  (Flancos por interrupción PORTx_IRQHandler -> Callback)
       ▼
  OSTaskSemPost(&TaskInputsTCB)
       │
       ▼
[Thread 1: Task_Inputs (Prio 4)]
       │  (Duerme con wait_ticks = wheelGetPendingTimeoutMs())
       │  (Decodifica tarjeta o extrae 1 gesto de evtQueue)
       │  (App_LockData -> escribe en g_app -> App_UnlockData)
       │  (Si queda evento en evtQueue: OSTimeDly(1) + auto-aviso si SemCtr == 0)
       ▼
  OSSemPost(&AccessWakeSem)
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
[HAL: led_matrix.c]  (s_framebuffer[64] -> GRB -> s_dma_pwm_buf[1586])
       │
       ▼
[MCAL: ftm_dma.c]  (FTM0_CH0/PTC1 -> DMAMUX 20 -> DMA0 -> DMA0_IRQHandler)
       │
       ▼
[Matriz LED 8x8 WS2812B]