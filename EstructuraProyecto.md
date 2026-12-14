# Estructura del Proyecto — Sistema de Control de Acceso (MK64F + Micrium uC/OS-III)

Este documento resume la arquitectura de software, la organización por capas, los hilos de ejecución (*threads*), el mecanismo de sincronización por **Mutex + Semáforos** y las plantillas base para desarrollar e integrar los drivers del Trabajo Práctico Final.

---

## 1. Arquitectura General por Capas (`SDK` $\to$ `mcal` $\to$ `hal` $\to$ `app`)

El proyecto mantiene una separación estricta de responsabilidades entre hardware y lógica de aplicación, permitiendo desarrollar y depurar primero sobre la placa **FRDM-K64F** y luego migrar sin cambios lógicos a la PCB propia con el microcontrolador **MK64FN1M0VLL12** (LQFP-100, 66 pines de I/O).

| Carpeta / Capa | Archivos principales | Responsabilidad |
| :--- | :--- | :--- |
| **`SDK/startup/`** | `main.c`<br>`startup_mk64f12.c` | Inicialización mínima de hardware (`hw_Init()`), arranque del kernel (`OSInit()`, `App_Init()`, `OSStart()`), y redirección de vectores `SysTick_Handler` y `PendSV_Handler` hacia Micrium $\mu\text{C/OS-III}$. |
| **`source/mcal/`** | `gpio.c` / `gpio.h`<br>`ftm_dma.c` / `ftm_dma.h` | Abstracción de periféricos internos del MK64F (registros `PORTx->PCR[n]`, pull-ups, filtros pasivos, interrupciones `PORTx_IRQHandler`, FTM y DMA). |
| **`source/hal/`** | `board_pins.h`<br>`card.c` / `card.h`<br>`wheel.c` / `wheel.h`<br>`led_matrix.c` / `led_matrix.h` | Drivers de dispositivos externos (lector de banda magnética, encoder rotativo, matriz LED $8\times8$ WS2812B). Reciben *callbacks* desde `app` para notificar eventos de interrupción sin acoplarse al RTOS. |
| **`source/app/`** | `App.c` / `App.h`<br>`app_types.h`<br>`user.c` / `user.h` | Orquestación de **3 threads**, estructura de estado global compartida (`g_app` de tipo `app_t`), exclusión mutua (`OS_MUTEX`), sincronización (`OS_SEM`), máquina de estados y validación de usuarios. |
| **`source/os_cfg/`** | `os_cfg.h`<br>`cpu_cfg.h` | Configuración del kernel Micrium $\mu\text{C/OS-III}$ (`OS_CFG_MUTEX_EN = 1u`, `OS_CFG_SEM_EN = 1u`, `OS_CFG_TASK_SEM_EN = 1u`). |

> **Nota sobre `App_Run()`:** A diferencia del diseño secuencial del TP1, `App_Run()` desaparece. Una vez invocado `OSStart(&err)` en `main.c`, el *Scheduler* de Micrium administra de forma concurrente los bucles `while (DEF_ON)` de cada *thread*.

---

## 2. Threads del Sistema (Capa `app`)

El sistema se divide en **3 hilos de ejecución** con pilas (`CPU_STK`) y bloques de control (`OS_TCB`) privados. En $\mu\text{C/OS-III}$, un número menor indica **mayor prioridad**.

| Thread | Prioridad | Stack (`CPU_STK`) | Rol y Responsabilidad | Mecanismo de Activación (Cero Polling) |
| :--- | :---: | :---: | :--- | :--- |
| **1. `Task_Inputs`**<br>*(Adquisición de Eventos)* | **Alta (`4u`)** | `256u` (1 KB) | Decodifica las tramas de la tarjeta magnética (`card.c`) y filtra/acumula los pasos y pulsaciones del encoder (`wheel.c`). Vuelca los resultados limpios en `g_app` bajo Mutex. | Duerme en `OSTaskSemPend()`. Las ISRs de hardware llaman al callback `App_NotifyInputFromISR()` (`OSTaskSemPost`). |
| **2. `Task_AccessCtrl`**<br>*(Lógica Principal / FSM)* | **Media (`5u`)** | `512u` (2 KB) | Ejecuta la máquina de estados principal (`APP_STATE_WAIT_CARD` $\to$ `ENTER_PIN` $\to$ `ACCESS_GRANTED` / `DENIED`), valida ID + PIN contra `user.c` y actualiza el estado en `g_app`. | Duerme en `OSSemPend(&AccessWakeSem, timeout)` esperando entradas nuevas o vencimiento de timeout de sesión (10 s). |
| **3. `Task_Display`**<br>*(Visualización / LEDs)* | **Media-Baja (`6u`)** | `256u` (1 KB) | Lee un *snapshot* del estado visual desde `g_app` bajo Mutex y comanda los drivers de salida (matriz LED WS2812B por DMA o displays) y animaciones periódicas. | Duerme en `OSSemPend(&DisplayWakeSem, 100u)` esperando cambios visuales o el tick de 100 ms para animaciones. |

---

## 3. Sincronización y Protección de Memoria (`Mutex` + `Semáforos`)

Para compartir variables globales entre los 3 hilos con el mínimo consumo de RAM y sin condiciones de carrera, cada primitiva del RTOS cumple un rol estricto:

1. **Exclusión Mutua (`AppDataMutex` — `OS_MUTEX`):**
   * Protege toda lectura y escritura sobre la estructura global `g_app`, garantizando consistencia de datos e incorporando herencia de prioridades (*Priority Inheritance*) automática en $\mu\text{C/OS-III}$.
   * **Regla de sección crítica ultracorta:** Se bloquea con `OSMutexPend()`, se copian o actualizan los campos necesarios en variables locales y se libera inmediatamente con `OSMutexPost()` antes de ejecutar demoras o llamadas a drivers.
   * **Prohibición en ISRs:** Nunca se llama a un Mutex desde una interrupción de hardware.
2. **Semáforo Nativo de Tarea (`OSTaskSemPost` / `OSTaskSemPend`):**
   * Conecta las interrupciones de hardware (`PORTx_IRQHandler` vía *callback*) con `Task_Inputs` sin reservar objetos `OS_SEM` adicionales en RAM.
3. **Semáforos de Despertar (`AccessWakeSem` y `DisplayWakeSem` — `OS_SEM`):**
   * `AccessWakeSem` (iniciado en `0u`): `Task_Inputs` lo postea tras escribir entradas nuevas en `g_app` para despertar a `Task_AccessCtrl`.
   * `DisplayWakeSem` (iniciado en `1u`): `Task_AccessCtrl` lo postea cuando cambia el estado visual (`g_app.display_dirty = true`) para despertar a `Task_Display` (arranca en `1u` para dibujar la pantalla inicial al iniciar el kernel).

---

## 4. Diagrama de Flujo de Datos y Control

```text
[Hardware: Lector Tarjeta / Encoder]
       │  (Flancos por interrupción PORTx_IRQHandler -> Callback)
       ▼
  OSTaskSemPost()  ──►  [Thread 1: Task_Inputs (Prio 4)]
                              │  (Decodifica trama / filtra rebote)
                              │  (Lock Mutex -> escribe entradas en g_app -> Unlock)
                              ▼
                         OSSemPost(&AccessWakeSem)
                              │
                              ▼
                        [Thread 2: Task_AccessCtrl (Prio 5)]
                              │  (Lock Mutex -> lee y limpia entradas -> Unlock)
                              │  (FSM: Valida ID + PIN + Piso)
                              │  (Lock Mutex -> actualiza estado en g_app -> Unlock)
                              ▼
                         OSSemPost(&DisplayWakeSem)
                              │
                              ▼
                        [Thread 3: Task_Display (Prio 6)]
                                 (Lock Mutex -> lee snapshot visual -> Unlock)
                                 ▼
                            [HAL -> Matriz LED / Display]