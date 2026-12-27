#ifndef LIXOS_MOUSE_H
#define LIXOS_MOUSE_H

#include <stdint.h>
#include <stdbool.h>
#include "driver.h"

struct MouseState {
    int32_t x;
    int32_t y;
    bool    left_btn;
    bool    right_btn;
    bool    middle_btn;
};

void mouse_init(void);
MouseState mouse_get_state(void);
void mouse_set_position(int32_t x, int32_t y);
void mouse_draw_cursor(int32_t x, int32_t y);
bool mouse_set_custom_cursor(const uint32_t *argb_pixels, uint32_t w, uint32_t h);
void mouse_reset_cursor(void);
bool mouse_has_custom_cursor(void);
const driver *mouse_get_driver(void);

#endif // LIXOS_MOUSE_H
