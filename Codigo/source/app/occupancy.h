#ifndef APP_OCCUPANCY_H
#define APP_OCCUPANCY_H

#include "app/user.h"

typedef enum { FLOOR_ENTERED, FLOOR_EXITED, FLOOR_FULL } floor_event_t;

// Cada usuario tiene un piso fijo. Llamar solo después de validar el PIN.
static inline floor_event_t toggleOccupancy(bool *inside, uint8_t *count) {
    if (*inside) {
        *inside = false;
        --*count;
        return FLOOR_EXITED;
    }
    if (*count >= MAX_PEOPLE_PER_FLOOR) return FLOOR_FULL;
    *inside = true;
    ++*count;
    return FLOOR_ENTERED;
}

#endif
