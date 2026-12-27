#ifndef LIXOS_COMPOSITOR_H
#define LIXOS_COMPOSITOR_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// 2D Geometric Rectangle
struct Rect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
};

// Independent Graphic Surface
struct Surface {
    uint32_t *pixels;
    uint32_t  width;
    uint32_t  height;
    uint32_t  pitch; // bytes per scanline
};

// Color manipulation utilities (ARGB8888)
namespace color {
    constexpr uint32_t make_argb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
        return (static_cast<uint32_t>(a) << 24) |
               (static_cast<uint32_t>(r) << 16) |
               (static_cast<uint32_t>(g) << 8)  |
               static_cast<uint32_t>(b);
    }

    constexpr uint8_t get_a(uint32_t c) { return (c >> 24) & 0xFF; }
    constexpr uint8_t get_r(uint32_t c) { return (c >> 16) & 0xFF; }
    constexpr uint8_t get_g(uint32_t c) { return (c >> 8)  & 0xFF; }
    constexpr uint8_t get_b(uint32_t c) { return c & 0xFF; }

    inline uint32_t blend(uint32_t bg, uint32_t fg) {
        uint32_t alpha = get_a(fg);
        if (alpha == 255) return fg;
        if (alpha == 0)   return bg;

        uint32_t inv_alpha = 255 - alpha;
        uint32_t r = (get_r(fg) * alpha + get_r(bg) * inv_alpha) / 255;
        uint32_t g = (get_g(fg) * alpha + get_g(bg) * inv_alpha) / 255;
        uint32_t b = (get_b(fg) * alpha + get_b(bg) * inv_alpha) / 255;

        return make_argb(255, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b));
    }

    constexpr uint32_t with_alpha(uint32_t c, uint8_t a) {
        return (static_cast<uint32_t>(a) << 24) | (c & 0x00FFFFFFU);
    }

    inline uint32_t lerp(uint32_t c1, uint32_t c2, uint32_t num, uint32_t den) {
        if (den == 0 || num == 0) return c1;
        if (num >= den) return c2;
        uint32_t a1 = get_a(c1), r1 = get_r(c1), g1 = get_g(c1), b1 = get_b(c1);
        uint32_t a2 = get_a(c2), r2 = get_r(c2), g2 = get_g(c2), b2 = get_b(c2);
        uint32_t a = a1 + ((a2 - a1) * num) / den; // works cleanly with unsigned/int cast below
        (void)a;
        int32_t ia = static_cast<int32_t>(a1) + ((static_cast<int32_t>(a2) - static_cast<int32_t>(a1)) * static_cast<int32_t>(num)) / static_cast<int32_t>(den);
        int32_t ir = static_cast<int32_t>(r1) + ((static_cast<int32_t>(r2) - static_cast<int32_t>(r1)) * static_cast<int32_t>(num)) / static_cast<int32_t>(den);
        int32_t ig = static_cast<int32_t>(g1) + ((static_cast<int32_t>(g2) - static_cast<int32_t>(g1)) * static_cast<int32_t>(num)) / static_cast<int32_t>(den);
        int32_t ib = static_cast<int32_t>(b1) + ((static_cast<int32_t>(b2) - static_cast<int32_t>(b1)) * static_cast<int32_t>(num)) / static_cast<int32_t>(den);
        return make_argb(static_cast<uint8_t>(ia), static_cast<uint8_t>(ir), static_cast<uint8_t>(ig), static_cast<uint8_t>(ib));
    }
}

constexpr size_t MAX_DIRTY_RECTS = 32;
constexpr size_t MAX_SCISSOR_DEPTH = 16;

struct CompositorStats {
    uint32_t dirty_count;
    uint32_t last_present_rects;
    uint32_t last_present_pixels;
    uint32_t total_presents;
};

enum class IconId : uint8_t {
    LOGO = 0,
    TERMINAL,
    SETTINGS,
    FOLDER,
    POWER,
    CLOSE,
    MAXIMIZE,
    MINIMIZE
};

// Core Compositor Management APIs
void compositor_init(void);
bool compositor_is_available(void);
uint32_t compositor_get_width(void);
uint32_t compositor_get_height(void);
uint32_t* compositor_get_backbuffer(void);

// Damage tracking & presentation (Multi-Dirty-Rect Queue)
void compositor_damage(int32_t x, int32_t y, int32_t w, int32_t h);
void compositor_damage_all(void);
void compositor_present(void);
void compositor_save_scene(void);
void compositor_restore_rect(int32_t x, int32_t y, int32_t w, int32_t h);
uint32_t compositor_get_dirty_count(void);
CompositorStats compositor_get_stats(void);

// Scissor / Clipping Stack
bool compositor_push_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void compositor_pop_clip(void);
Rect compositor_get_clip(void);

// Drawing primitives into backbuffer
void compositor_draw_pixel(int32_t x, int32_t y, uint32_t color);
void compositor_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void compositor_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void compositor_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color);
void compositor_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t color);
void compositor_fill_circle_aa(int32_t cx, int32_t cy, int32_t radius, uint32_t color);
void compositor_fill_gradient_v(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t top_color, uint32_t bottom_color);
void compositor_fill_gradient_h(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t left_color, uint32_t right_color);
void compositor_draw_soft_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t spread, int32_t radius, uint8_t max_alpha);
void compositor_draw_surface(const Surface *surf, int32_t dest_x, int32_t dest_y, const Rect *clip = nullptr);
void compositor_draw_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg = 0, bool transparent = true);
void compositor_draw_string(int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg = 0, bool transparent = true);
void compositor_draw_char_scaled(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg, bool transparent, uint32_t scale);
void compositor_draw_string_scaled(int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg, bool transparent, uint32_t scale);
void compositor_draw_icon(int32_t x, int32_t y, int32_t size, IconId icon, uint32_t fg, uint32_t accent);

#endif // LIXOS_COMPOSITOR_H
