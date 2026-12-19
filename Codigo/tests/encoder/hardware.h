#pragma once
#include <stdint.h>
typedef struct { uint32_t ISFR, PDIR; } mock_port_t;
extern mock_port_t portB, portD;
#define PORTB (&portB)
#define GPIOB (&portB)
#define PORTD (&portD)
#define __get_PRIMASK() 0u
#define __disable_irq() ((void)0)
#define __set_PRIMASK(x) ((void)(x))
