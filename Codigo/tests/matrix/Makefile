# Desde Codigo/Debug, luego de compilar el proyecto en MCUXpresso:
# make -f ../tests/matrix/Makefile
CPU = -mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard -mthumb
OBJS = SDK/startup/startup_mk64f12.o SDK/startup/hardware.o SDK/CMSIS/system_MK64F12.o \
       source/mcal/gpio.o source/hal/leds.o source/hal/display.o source/hal/led_matrix.o source/mcal/ftm_dma.o
matrix-test.axf: ../tests/matrix/main.c $(OBJS) controlDeAccesos_Debug.ld
	arm-none-eabi-gcc $(CPU) -g -Wall -DCPU_MK64FN1M0VLL12 -D__USE_CMSIS \
	  -I../source -I../SDK/CMSIS -I../SDK/startup -nostdlib -Wl,--gc-sections \
	  -T controlDeAccesos_Debug.ld -o $@ $< $(OBJS)
