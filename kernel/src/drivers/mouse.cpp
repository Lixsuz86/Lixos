#include "mouse.h"
#include "io.h"
#include "idt.h"
#include "apic.h"
#include "ioapic.h"
#include "compositor.h"
#include "kprint.h"
#include "irq_lock.h"
#include "string.h"

namespace {
    constexpr uint16_t PS2_DATA_PORT   = 0x60;
    constexpr uint16_t PS2_STATUS_PORT = 0x64;
    constexpr uint8_t  MOUSE_IRQ_VECTOR = 0x2C; // 32 + 12

    MouseState g_state = { 400, 300, false, false, false };

    bool g_mouse_initialized = false;
    uint8_t g_mouse_cycle = 0;
    uint8_t g_mouse_bytes[3] = { 0, 0, 0 };

    void mouse_wait_write(void) {
        int timeout = 100000;
        while ((inb(PS2_STATUS_PORT) & 0x02) && --timeout > 0) {
            asm volatile("pause");
        }
    }

    void mouse_wait_read(void) {
        int timeout = 100000;
        while (!(inb(PS2_STATUS_PORT) & 0x01) && --timeout > 0) {
            asm volatile("pause");
        }
    }

    void mouse_write_cmd(uint8_t cmd) {
        mouse_wait_write();
        outb(PS2_STATUS_PORT, 0xD4); // Tell controller next byte goes to mouse
        mouse_wait_write();
        outb(PS2_DATA_PORT, cmd);
    }

    uint8_t mouse_read(void) {
        mouse_wait_read();
        return inb(PS2_DATA_PORT);
    }

    void mouse_isr(interrupt_frame *frame) {
        (void)frame;

        uint8_t status = inb(PS2_STATUS_PORT);
        while ((status & 0x01) && (status & 0x20)) {
            uint8_t data = inb(PS2_DATA_PORT);

            g_mouse_bytes[g_mouse_cycle++] = data;

            if (g_mouse_cycle == 3) {
                g_mouse_cycle = 0;

                uint8_t flags = g_mouse_bytes[0];
                // Byte 0 bit 3 must be 1 in standard PS/2 mouse packets
                if (!(flags & 0x08)) {
                    status = inb(PS2_STATUS_PORT);
                    continue; // Out of sync, skip packet
                }

                int32_t dx = static_cast<int32_t>(g_mouse_bytes[1]);
                int32_t dy = static_cast<int32_t>(g_mouse_bytes[2]);

                if (flags & 0x10) dx |= ~0xFF; // X sign bit
                if (flags & 0x20) dy |= ~0xFF; // Y sign bit

                g_state.left_btn   = (flags & 0x01) != 0;
                g_state.right_btn  = (flags & 0x02) != 0;
                g_state.middle_btn = (flags & 0x04) != 0;

                g_state.x += dx;
                g_state.y -= dy; // Inverted Y in PS/2

                // Screen boundaries clamping
                uint32_t sw = compositor_get_width();
                uint32_t sh = compositor_get_height();
                if (sw > 0 && sh > 0) {
                    if (g_state.x < 0) g_state.x = 0;
                    if (g_state.y < 0) g_state.y = 0;
                    if (g_state.x >= static_cast<int32_t>(sw)) g_state.x = sw - 1;
                    if (g_state.y >= static_cast<int32_t>(sh)) g_state.y = sh - 1;
                }
            }
            status = inb(PS2_STATUS_PORT);
        }

        lapic_eoi();
    }

    // Modern 12x18 Arrow Cursor Bitmap
    // '.' = Transparent, 'B' = Black Border, 'W' = White Fill
    constexpr uint32_t MAX_CUSTOM_CURSOR_W = 24;
    constexpr uint32_t MAX_CUSTOM_CURSOR_H = 24;
    uint32_t g_custom_cursor[MAX_CUSTOM_CURSOR_W * MAX_CUSTOM_CURSOR_H];
    uint32_t g_custom_cursor_w = 0;
    uint32_t g_custom_cursor_h = 0;
    bool     g_has_custom_cursor = false;

    const char *cursor_bitmap[18] = {
        "B...........",
        "BB..........",
        "BWB.........",
        "BWWB........",
        "BWWWB.......",
        "BWWWWB......",
        "BWWWWWB.....",
        "BWWWWWWB....",
        "BWWWWWWWB...",
        "BWWWWWWWWB..",
        "BWWWWWWWWWB.",
        "BWWWWBBBBBB.",
        "BWWWB.......",
        "BWBB........",
        "BB.B........",
        "B..B........",
        "...B........",
        "............"
    };

    bool mouse_drv_init(void) {
        if (!g_mouse_initialized) {
            mouse_init();
        }
        return g_mouse_initialized;
    }

    size_t mouse_drv_read(void *buffer, size_t count) {
        if (!buffer || count < sizeof(MouseState)) return 0;
        MouseState st = mouse_get_state();
        memcpy(buffer, &st, sizeof(MouseState));
        return sizeof(MouseState);
    }

    int mouse_drv_ioctl(uint32_t cmd, void *arg) {
        if (cmd == driver_ioctl_cmd::GET_STATUS && arg) {
            *static_cast<uint32_t *>(arg) = g_mouse_initialized ? 1 : 0;
            return 0;
        }
        if (cmd == driver_ioctl_cmd::MOUSE_GET_POS && arg) {
            MouseState st = mouse_get_state();
            int32_t *pos = static_cast<int32_t *>(arg);
            pos[0] = st.x;
            pos[1] = st.y;
            return 0;
        }
        return -1;
    }

    const driver g_mouse_drv_instance = {
        "PS/2 Auxiliary Mouse Driver",
        driver_type::MOUSE,
        mouse_drv_init,
        mouse_drv_read,
        nullptr,
        mouse_drv_ioctl,
        nullptr
    };
}

void mouse_init(void) {
    if (g_mouse_initialized) return;
    // 1. Enable auxiliary mouse port on PS/2 controller
    mouse_wait_write();
    outb(PS2_STATUS_PORT, 0xA8);

    // 2. Read Controller Configuration Byte
    mouse_wait_write();
    outb(PS2_STATUS_PORT, 0x20);
    uint8_t config = mouse_read();

    // Enable IRQ12 (bit 1) and enable mouse clock (clear bit 5)
    config |= 0x02;
    config &= ~0x20;

    mouse_wait_write();
    outb(PS2_STATUS_PORT, 0x60);
    mouse_wait_write();
    outb(PS2_DATA_PORT, config);

    // 3. Reset and enable streaming mode on mouse
    mouse_write_cmd(0xF6); // Set default settings
    mouse_read();          // ACK (0xFA)

    mouse_write_cmd(0xF4); // Enable data reporting
    mouse_read();          // ACK (0xFA)

    // 4. Register ISR and map IRQ12 on IO-APIC
    idt_register_handler(MOUSE_IRQ_VECTOR, mouse_isr);
    ioapic_set_irq(12, MOUSE_IRQ_VECTOR, 0, false);

    // Initial center position
    uint32_t sw = compositor_get_width();
    uint32_t sh = compositor_get_height();
    g_state.x = (sw > 0) ? sw / 2 : 400;
    g_state.y = (sh > 0) ? sh / 2 : 300;

    g_mouse_initialized = true;
    kprintf("[ OK ] PS/2 Mouse Driver Initialized: IRQ 12 -> Vector 0x%02x, Pos (%d, %d)\n",
            MOUSE_IRQ_VECTOR, g_state.x, g_state.y);
}

MouseState mouse_get_state(void) {
    InterruptLock lock;
    return g_state;
}

void mouse_set_position(int32_t x, int32_t y) {
    InterruptLock lock;
    g_state.x = x;
    g_state.y = y;
}

bool mouse_set_custom_cursor(const uint32_t *argb_pixels, uint32_t w, uint32_t h) {
    if (!argb_pixels || w == 0 || h == 0 ||
        w > MAX_CUSTOM_CURSOR_W || h > MAX_CUSTOM_CURSOR_H) {
        return false;
    }
    InterruptLock lock;
    memcpy(g_custom_cursor, argb_pixels, static_cast<size_t>(w) * h * sizeof(uint32_t));
    g_custom_cursor_w = w;
    g_custom_cursor_h = h;
    g_has_custom_cursor = true;
    return true;
}

void mouse_reset_cursor(void) {
    InterruptLock lock;
    g_has_custom_cursor = false;
    g_custom_cursor_w = 0;
    g_custom_cursor_h = 0;
}

bool mouse_has_custom_cursor(void) {
    return g_has_custom_cursor;
}

void mouse_draw_cursor(int32_t x, int32_t y) {
    if (g_has_custom_cursor && g_custom_cursor_w > 0 && g_custom_cursor_h > 0) {
        for (uint32_t row = 0; row < g_custom_cursor_h; ++row) {
            for (uint32_t col = 0; col < g_custom_cursor_w; ++col) {
                uint32_t px = g_custom_cursor[row * g_custom_cursor_w + col];
                if ((px >> 24) > 0) {
                    compositor_draw_pixel(x + static_cast<int32_t>(col),
                                          y + static_cast<int32_t>(row), px);
                }
            }
        }
        compositor_damage(x, y, static_cast<int32_t>(g_custom_cursor_w),
                          static_cast<int32_t>(g_custom_cursor_h));
        return;
    }

    constexpr uint32_t COLOR_BORDER = 0xFF000000;
    constexpr uint32_t COLOR_FILL   = 0xFFFFFFFF;

    for (int row = 0; row < 18; ++row) {
        for (int col = 0; col < 12; ++col) {
            char pixel = cursor_bitmap[row][col];
            if (pixel == 'B') {
                compositor_draw_pixel(x + col, y + row, COLOR_BORDER);
            } else if (pixel == 'W') {
                compositor_draw_pixel(x + col, y + row, COLOR_FILL);
            }
        }
    }
    compositor_damage(x, y, 12, 18);
}

const driver *mouse_get_driver(void) {
    return &g_mouse_drv_instance;
}
