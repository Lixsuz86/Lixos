#include "compositor.h"
#include "fb.h"
#include "font.h"
#include "pmm.h"
#include "vmm.h"
#include "string.h"
#include "kprint.h"

namespace {
    uint32_t *g_hw_buffer = nullptr;
    uint32_t *g_backbuffer = nullptr;
    uint32_t *g_scene_buffer = nullptr;
    uint32_t  g_width = 0;
    uint32_t  g_height = 0;
    uint32_t  g_pitch = 0; // bytes per line

    // Multi-dirty-rect damage queue
    struct DirtyBox {
        int32_t x1;
        int32_t y1;
        int32_t x2;
        int32_t y2;
    };

    DirtyBox g_dirty_rects[MAX_DIRTY_RECTS];
    size_t   g_dirty_count = 0;
    uint32_t g_last_present_rects = 0;
    uint32_t g_last_present_pixels = 0;
    uint32_t g_total_presents = 0;

    // Scissor / clipping stack
    Rect   g_clip_stack[MAX_SCISSOR_DEPTH];
    size_t g_clip_depth = 0;

    inline void clip_bounds(int32_t &x1, int32_t &y1, int32_t &x2, int32_t &y2) {
        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 > static_cast<int32_t>(g_width))  x2 = static_cast<int32_t>(g_width);
        if (y2 > static_cast<int32_t>(g_height)) y2 = static_cast<int32_t>(g_height);

        if (g_clip_depth > 0) {
            const Rect &c = g_clip_stack[g_clip_depth - 1];
            int32_t cx2 = c.x + c.w;
            int32_t cy2 = c.y + c.h;
            if (c.x > x1) x1 = c.x;
            if (c.y > y1) y1 = c.y;
            if (cx2 < x2) x2 = cx2;
            if (cy2 < y2) y2 = cy2;
        }
    }

    inline bool is_in_clip(int32_t x, int32_t y) {
        if (x < 0 || y < 0 || x >= static_cast<int32_t>(g_width) || y >= static_cast<int32_t>(g_height)) {
            return false;
        }
        if (g_clip_depth > 0) {
            const Rect &c = g_clip_stack[g_clip_depth - 1];
            if (x < c.x || y < c.y || x >= c.x + c.w || y >= c.y + c.h) {
                return false;
            }
        }
        return true;
    }

    inline void blend_coverage_pixel(uint32_t *dst_ptr, uint32_t fg, uint8_t coverage) {
        if (coverage == 0) return;
        uint32_t a = color::get_a(fg);
        if (a == 0) return;
        uint32_t eff_a = (coverage == 255) ? a : ((a * coverage + 127) / 255);
        if (eff_a == 0) return;
        if (eff_a >= 255) {
            *dst_ptr = fg | 0xFF000000U;
        } else {
            uint32_t fg_scaled = color::with_alpha(fg, static_cast<uint8_t>(eff_a));
            *dst_ptr = color::blend(*dst_ptr, fg_scaled);
        }
    }

    void expand_damage(int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
        if (g_width == 0 || g_height == 0) return;
        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 >= static_cast<int32_t>(g_width))  x2 = static_cast<int32_t>(g_width) - 1;
        if (y2 >= static_cast<int32_t>(g_height)) y2 = static_cast<int32_t>(g_height) - 1;

        if (x1 > x2 || y1 > y2) return;

        // Fast path: full-screen damage replaces entire queue
        if (x1 == 0 && y1 == 0 &&
            x2 == static_cast<int32_t>(g_width) - 1 &&
            y2 == static_cast<int32_t>(g_height) - 1) {
            g_dirty_rects[0] = { x1, y1, x2, y2 };
            g_dirty_count = 1;
            return;
        }

        for (size_t i = 0; i < g_dirty_count; ) {
            DirtyBox &r = g_dirty_rects[i];

            // Already covered by existing dirty rect
            if (x1 >= r.x1 && y1 >= r.y1 && x2 <= r.x2 && y2 <= r.y2) {
                return;
            }

            // New rect completely covers existing rect -> remove existing
            if (r.x1 >= x1 && r.y1 >= y1 && r.x2 <= x2 && r.y2 <= y2) {
                r = g_dirty_rects[--g_dirty_count];
                continue;
            }

            // Coalesce overlapping or directly touching rects when union overhead is small
            if (x1 <= r.x2 + 1 && x2 + 1 >= r.x1 &&
                y1 <= r.y2 + 1 && y2 + 1 >= r.y1) {
                int32_t ux1 = (x1 < r.x1) ? x1 : r.x1;
                int32_t uy1 = (y1 < r.y1) ? y1 : r.y1;
                int32_t ux2 = (x2 > r.x2) ? x2 : r.x2;
                int32_t uy2 = (y2 > r.y2) ? y2 : r.y2;

                uint64_t u_area = static_cast<uint64_t>(ux2 - ux1 + 1) * static_cast<uint64_t>(uy2 - uy1 + 1);
                uint64_t r_area = static_cast<uint64_t>(r.x2 - r.x1 + 1) * static_cast<uint64_t>(r.y2 - r.y1 + 1);
                uint64_t n_area = static_cast<uint64_t>(x2 - x1 + 1) * static_cast<uint64_t>(y2 - y1 + 1);

                if (u_area <= r_area + n_area + 2048) {
                    x1 = ux1;
                    y1 = uy1;
                    x2 = ux2;
                    y2 = uy2;
                    r = g_dirty_rects[--g_dirty_count];
                    i = 0;
                    continue;
                }
            }
            ++i;
        }

        if (g_dirty_count < MAX_DIRTY_RECTS) {
            g_dirty_rects[g_dirty_count++] = { x1, y1, x2, y2 };
            return;
        }

        // Queue full: merge with the existing rect that minimizes wasted union area
        size_t best_idx = 0;
        uint64_t best_delta = ~0ULL;
        uint64_t n_area = static_cast<uint64_t>(x2 - x1 + 1) * static_cast<uint64_t>(y2 - y1 + 1);

        for (size_t i = 0; i < g_dirty_count; ++i) {
            const DirtyBox &r = g_dirty_rects[i];
            int32_t ux1 = (x1 < r.x1) ? x1 : r.x1;
            int32_t uy1 = (y1 < r.y1) ? y1 : r.y1;
            int32_t ux2 = (x2 > r.x2) ? x2 : r.x2;
            int32_t uy2 = (y2 > r.y2) ? y2 : r.y2;

            uint64_t u_area = static_cast<uint64_t>(ux2 - ux1 + 1) * static_cast<uint64_t>(uy2 - uy1 + 1);
            uint64_t r_area = static_cast<uint64_t>(r.x2 - r.x1 + 1) * static_cast<uint64_t>(r.y2 - r.y1 + 1);
            uint64_t delta = (u_area > r_area + n_area) ? (u_area - r_area) : u_area;
            if (delta < best_delta) {
                best_delta = delta;
                best_idx = i;
            }
        }

        DirtyBox &dst = g_dirty_rects[best_idx];
        if (x1 < dst.x1) dst.x1 = x1;
        if (y1 < dst.y1) dst.y1 = y1;
        if (x2 > dst.x2) dst.x2 = x2;
        if (y2 > dst.y2) dst.y2 = y2;
    }
}

void compositor_init(void) {
    struct limine_framebuffer *fb = fb_get_struct();
    if (!fb || !fb->address || fb->bpp != 32) {
        kprintf("[COMPOSITOR] Error: No 32bpp framebuffer available!\n");
        return;
    }

    g_width = static_cast<uint32_t>(fb->width);
    g_height = static_cast<uint32_t>(fb->height);
    g_pitch = static_cast<uint32_t>(fb->pitch);
    g_hw_buffer = static_cast<uint32_t *>(fb->address);

    size_t total_bytes = g_height * g_pitch;
    size_t page_count = (total_bytes + 4095) / 4096;

    uint64_t phys = pmm_alloc_pages(page_count);
    if (!phys) {
        kprintf("[COMPOSITOR] Error: Failed to allocate %u KB for backbuffer!\n",
                static_cast<uint32_t>(total_bytes / 1024));
        return;
    }

    g_backbuffer = reinterpret_cast<uint32_t *>(phys + vmm_get_hhdm_offset());
    memset(g_backbuffer, 0, total_bytes);

    uint64_t scene_phys = pmm_alloc_pages(page_count);
    if (scene_phys) {
        g_scene_buffer = reinterpret_cast<uint32_t *>(scene_phys + vmm_get_hhdm_offset());
        memset(g_scene_buffer, 0, total_bytes);
    }

    compositor_damage_all();
    kprintf("[ OK ] Compositor Initialized: %ux%u (Pitch %u bytes, Double Buffering Active)\n",
            g_width, g_height, g_pitch);
}

bool compositor_is_available(void) {
    return (g_hw_buffer != nullptr && g_backbuffer != nullptr);
}

uint32_t compositor_get_width(void) {
    return g_width;
}

uint32_t compositor_get_height(void) {
    return g_height;
}

uint32_t* compositor_get_backbuffer(void) {
    return g_backbuffer;
}

void compositor_damage(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) return;
    expand_damage(x, y, x + w - 1, y + h - 1);
}

void compositor_damage_all(void) {
    expand_damage(0, 0, g_width - 1, g_height - 1);
}

void compositor_present(void) {
    if (!compositor_is_available() || g_dirty_count == 0) {
        return;
    }

    uint32_t pixels_per_pitch = g_pitch / 4;
    uint32_t total_pixels = 0;

    for (size_t i = 0; i < g_dirty_count; ++i) {
        const DirtyBox &r = g_dirty_rects[i];
        size_t copy_pixels = static_cast<size_t>(r.x2 - r.x1 + 1);
        for (int32_t y = r.y1; y <= r.y2; ++y) {
            uint32_t *src_line = g_backbuffer + (y * pixels_per_pitch) + r.x1;
            uint32_t *dst_line = g_hw_buffer   + (y * pixels_per_pitch) + r.x1;
            memcpy(dst_line, src_line, copy_pixels * sizeof(uint32_t));
        }
        total_pixels += static_cast<uint32_t>(copy_pixels) * static_cast<uint32_t>(r.y2 - r.y1 + 1);
    }

    g_last_present_rects = static_cast<uint32_t>(g_dirty_count);
    g_last_present_pixels = total_pixels;
    g_total_presents++;
    g_dirty_count = 0;
}

uint32_t compositor_get_dirty_count(void) {
    return static_cast<uint32_t>(g_dirty_count);
}

CompositorStats compositor_get_stats(void) {
    CompositorStats st{};
    st.dirty_count = static_cast<uint32_t>(g_dirty_count);
    st.last_present_rects = g_last_present_rects;
    st.last_present_pixels = g_last_present_pixels;
    st.total_presents = g_total_presents;
    return st;
}

bool compositor_push_clip(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (g_clip_depth >= MAX_SCISSOR_DEPTH) {
        return false;
    }
    int32_t x1 = x;
    int32_t y1 = y;
    int32_t x2 = x + w;
    int32_t y2 = y + h;
    clip_bounds(x1, y1, x2, y2);
    if (x2 < x1) x2 = x1;
    if (y2 < y1) y2 = y1;
    g_clip_stack[g_clip_depth++] = { x1, y1, x2 - x1, y2 - y1 };
    return true;
}

void compositor_pop_clip(void) {
    if (g_clip_depth > 0) {
        g_clip_depth--;
    }
}

Rect compositor_get_clip(void) {
    if (g_clip_depth > 0) {
        return g_clip_stack[g_clip_depth - 1];
    }
    return { 0, 0, static_cast<int32_t>(g_width), static_cast<int32_t>(g_height) };
}

void compositor_save_scene(void) {
    if (!g_backbuffer || !g_scene_buffer) return;
    size_t total_bytes = static_cast<size_t>(g_height) * g_pitch;
    memcpy(g_scene_buffer, g_backbuffer, total_bytes);
}

void compositor_restore_rect(int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!g_backbuffer || !g_scene_buffer || w <= 0 || h <= 0) return;

    int32_t x1 = (x < 0) ? 0 : x;
    int32_t y1 = (y < 0) ? 0 : y;
    int32_t x2 = (x + w > static_cast<int32_t>(g_width)) ? static_cast<int32_t>(g_width) : x + w;
    int32_t y2 = (y + h > static_cast<int32_t>(g_height)) ? static_cast<int32_t>(g_height) : y + h;
    if (x1 >= x2 || y1 >= y2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    size_t row_bytes = static_cast<size_t>(x2 - x1) * sizeof(uint32_t);
    for (int32_t py = y1; py < y2; ++py) {
        uint32_t *dst = g_backbuffer + (py * pixels_per_pitch) + x1;
        const uint32_t *src = g_scene_buffer + (py * pixels_per_pitch) + x1;
        memcpy(dst, src, row_bytes);
    }
    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_draw_pixel(int32_t x, int32_t y, uint32_t c) {
    if (!g_backbuffer || !is_in_clip(x, y)) return;
    uint32_t *dst = &g_backbuffer[y * (g_pitch / 4) + x];
    uint8_t a = color::get_a(c);
    if (a == 255) {
        *dst = c;
    } else if (a > 0) {
        *dst = color::blend(*dst, c);
    }
    expand_damage(x, y, x, y);
}

void compositor_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t c) {
    if (!g_backbuffer || w <= 0 || h <= 0) return;

    int32_t x1 = x;
    int32_t y1 = y;
    int32_t x2 = x + w;
    int32_t y2 = y + h;
    clip_bounds(x1, y1, x2, y2);

    if (x1 >= x2 || y1 >= y2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    uint8_t alpha = color::get_a(c);

    if (alpha == 255) {
        // Fully opaque fast fill (64-bit paired writes where aligned)
        uint64_t cc = (static_cast<uint64_t>(c) << 32) | c;
        int32_t width = x2 - x1;
        for (int32_t py = y1; py < y2; ++py) {
            uint32_t *row = g_backbuffer + (py * pixels_per_pitch) + x1;
            int32_t count = width;
            if (count > 0 && (reinterpret_cast<uintptr_t>(row) & 7)) {
                *row++ = c;
                --count;
            }
            uint64_t *row64 = reinterpret_cast<uint64_t *>(row);
            while (count >= 2) {
                *row64++ = cc;
                count -= 2;
            }
            if (count > 0) {
                *reinterpret_cast<uint32_t *>(row64) = c;
            }
        }
    } else if (alpha > 0) {
        // Alpha blended fill
        for (int32_t py = y1; py < y2; ++py) {
            uint32_t *row = g_backbuffer + (py * pixels_per_pitch);
            for (int32_t px = x1; px < x2; ++px) {
                row[px] = color::blend(row[px], c);
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    compositor_fill_rect(x, y, w, 1, color);             // Top
    compositor_fill_rect(x, y + h - 1, w, 1, color);     // Bottom
    if (h > 2) {
        compositor_fill_rect(x, y + 1, 1, h - 2, color);         // Left
        compositor_fill_rect(x + w - 1, y + 1, 1, h - 2, color); // Right
    }
}

void compositor_fill_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t c) {
    if (!g_backbuffer || w <= 0 || h <= 0) return;
    if (radius <= 0) {
        compositor_fill_rect(x, y, w, h, c);
        return;
    }

    int32_t r = radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) {
        compositor_fill_rect(x, y, w, h, c);
        return;
    }

    // Fast-fill interior non-corner strips
    if (w - 2 * r > 0) {
        compositor_fill_rect(x + r, y, w - 2 * r, r, c);
        compositor_fill_rect(x + r, y + h - r, w - 2 * r, r, c);
    }
    if (h - 2 * r > 0) {
        compositor_fill_rect(x, y + r, w, h - 2 * r, c);
    }

    // 4 Anti-aliased corners (pure integer distance squared in 2x subpixel space)
    int32_t bx1 = x, by1 = y, bx2 = x + w, by2 = y + h;
    clip_bounds(bx1, by1, bx2, by2);
    if (bx1 >= bx2 || by1 >= by2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    int32_t two_r = 2 * r;
    int32_t in2 = (two_r - 1) * (two_r - 1);
    int32_t out2 = (two_r + 1) * (two_r + 1);
    int32_t span = 8 * r;

    auto draw_corner = [&](int32_t ox0, int32_t oy0, bool flip_x, bool flip_y) {
        int32_t cx1 = ox0, cy1 = oy0, cx2 = ox0 + r, cy2 = oy0 + r;
        if (cx1 < bx1) cx1 = bx1;
        if (cy1 < by1) cy1 = by1;
        if (cx2 > bx2) cx2 = bx2;
        if (cy2 > by2) cy2 = by2;
        if (cx1 >= cx2 || cy1 >= cy2) return;

        for (int32_t py = cy1; py < cy2; ++py) {
            int32_t ly = py - oy0;
            int32_t dy = flip_y ? (2 * ly + 1) : (two_r - (2 * ly + 1));
            int32_t dy2 = dy * dy;
            uint32_t *row = g_backbuffer + (py * pixels_per_pitch);

            for (int32_t px = cx1; px < cx2; ++px) {
                int32_t lx = px - ox0;
                int32_t dx = flip_x ? (2 * lx + 1) : (two_r - (2 * lx + 1));
                int32_t d2 = dx * dx + dy2;
                if (d2 <= in2) {
                    blend_coverage_pixel(&row[px], c, 255);
                } else if (d2 < out2) {
                    uint8_t cov = static_cast<uint8_t>(((out2 - d2) * 255) / span);
                    blend_coverage_pixel(&row[px], c, cov);
                }
            }
        }
    };

    draw_corner(x,         y,         false, false); // Top-Left
    draw_corner(x + w - r, y,         true,  false); // Top-Right
    draw_corner(x,         y + h - r, false, true);  // Bottom-Left
    draw_corner(x + w - r, y + h - r, true,  true);  // Bottom-Right

    expand_damage(bx1, by1, bx2 - 1, by2 - 1);
}

void compositor_draw_rounded_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint32_t c) {
    if (!g_backbuffer || w <= 0 || h <= 0) return;
    if (radius <= 1) {
        compositor_draw_rect(x, y, w, h, c);
        return;
    }

    int32_t r = radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 1) {
        compositor_draw_rect(x, y, w, h, c);
        return;
    }

    if (w - 2 * r > 0) {
        compositor_fill_rect(x + r, y, w - 2 * r, 1, c);
        compositor_fill_rect(x + r, y + h - 1, w - 2 * r, 1, c);
    }
    if (h - 2 * r > 0) {
        compositor_fill_rect(x, y + r, 1, h - 2 * r, c);
        compositor_fill_rect(x + w - 1, y + r, 1, h - 2 * r, c);
    }

    int32_t bx1 = x, by1 = y, bx2 = x + w, by2 = y + h;
    clip_bounds(bx1, by1, bx2, by2);
    if (bx1 >= bx2 || by1 >= by2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    int32_t two_r = 2 * r;
    int32_t mid2 = (two_r - 1) * (two_r - 1);
    int32_t out2 = (two_r + 1) * (two_r + 1);
    int32_t in2  = (two_r - 3) * (two_r - 3);
    int32_t out_span = 8 * r;
    int32_t in_span  = 8 * (r - 1);

    auto draw_arc = [&](int32_t ox0, int32_t oy0, bool flip_x, bool flip_y) {
        int32_t cx1 = ox0, cy1 = oy0, cx2 = ox0 + r, cy2 = oy0 + r;
        if (cx1 < bx1) cx1 = bx1;
        if (cy1 < by1) cy1 = by1;
        if (cx2 > bx2) cx2 = bx2;
        if (cy2 > by2) cy2 = by2;
        if (cx1 >= cx2 || cy1 >= cy2) return;

        for (int32_t py = cy1; py < cy2; ++py) {
            int32_t ly = py - oy0;
            int32_t dy = flip_y ? (2 * ly + 1) : (two_r - (2 * ly + 1));
            int32_t dy2 = dy * dy;
            uint32_t *row = g_backbuffer + (py * pixels_per_pitch);

            for (int32_t px = cx1; px < cx2; ++px) {
                int32_t lx = px - ox0;
                int32_t dx = flip_x ? (2 * lx + 1) : (two_r - (2 * lx + 1));
                int32_t d2 = dx * dx + dy2;
                if (d2 <= in2 || d2 >= out2) continue;

                int32_t ocov = (d2 <= mid2) ? 255 : (((out2 - d2) * 255) / out_span);
                int32_t icov = (d2 >= mid2) ? 255 : (((d2 - in2) * 255) / in_span);
                int32_t cov = (ocov < icov) ? ocov : icov;
                if (cov > 0) {
                    blend_coverage_pixel(&row[px], c, static_cast<uint8_t>(cov));
                }
            }
        }
    };

    draw_arc(x,         y,         false, false);
    draw_arc(x + w - r, y,         true,  false);
    draw_arc(x,         y + h - r, false, true);
    draw_arc(x + w - r, y + h - r, true,  true);

    expand_damage(bx1, by1, bx2 - 1, by2 - 1);
}

void compositor_fill_circle_aa(int32_t cx, int32_t cy, int32_t radius, uint32_t c) {
    if (!g_backbuffer || radius <= 0) return;

    int32_t x1 = cx - radius, y1 = cy - radius;
    int32_t x2 = cx + radius + 1, y2 = cy + radius + 1;
    clip_bounds(x1, y1, x2, y2);
    if (x1 >= x2 || y1 >= y2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    int32_t two_r = 2 * radius;
    int32_t in2 = (two_r - 1) * (two_r - 1);
    int32_t out2 = (two_r + 1) * (two_r + 1);
    int32_t span = 8 * radius;

    for (int32_t py = y1; py < y2; ++py) {
        int32_t dy = 2 * (py - cy);
        int32_t dy2 = dy * dy;
        uint32_t *row = g_backbuffer + (py * pixels_per_pitch);

        for (int32_t px = x1; px < x2; ++px) {
            int32_t dx = 2 * (px - cx);
            int32_t d2 = dx * dx + dy2;
            if (d2 <= in2) {
                blend_coverage_pixel(&row[px], c, 255);
            } else if (d2 < out2) {
                uint8_t cov = static_cast<uint8_t>(((out2 - d2) * 255) / span);
                blend_coverage_pixel(&row[px], c, cov);
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_fill_gradient_v(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t top_color, uint32_t bottom_color) {
    if (!g_backbuffer || w <= 0 || h <= 0) return;

    int32_t x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    clip_bounds(x1, y1, x2, y2);
    if (x1 >= x2 || y1 >= y2) return;

    uint32_t den = (h > 1) ? static_cast<uint32_t>(h - 1) : 1;
    uint32_t pixels_per_pitch = g_pitch / 4;

    for (int32_t py = y1; py < y2; ++py) {
        uint32_t num = static_cast<uint32_t>(py - y);
        uint32_t row_col = color::lerp(top_color, bottom_color, num, den);
        uint8_t alpha = color::get_a(row_col);
        uint32_t *row = g_backbuffer + (py * pixels_per_pitch);

        if (alpha == 255) {
            for (int32_t px = x1; px < x2; ++px) {
                row[px] = row_col;
            }
        } else if (alpha > 0) {
            for (int32_t px = x1; px < x2; ++px) {
                row[px] = color::blend(row[px], row_col);
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_fill_gradient_h(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t left_color, uint32_t right_color) {
    if (!g_backbuffer || w <= 0 || h <= 0) return;

    int32_t x1 = x, y1 = y, x2 = x + w, y2 = y + h;
    clip_bounds(x1, y1, x2, y2);
    if (x1 >= x2 || y1 >= y2) return;

    uint32_t den = (w > 1) ? static_cast<uint32_t>(w - 1) : 1;
    uint32_t pixels_per_pitch = g_pitch / 4;

    for (int32_t px = x1; px < x2; ++px) {
        uint32_t num = static_cast<uint32_t>(px - x);
        uint32_t col_c = color::lerp(left_color, right_color, num, den);
        uint8_t alpha = color::get_a(col_c);
        if (alpha == 0) continue;

        for (int32_t py = y1; py < y2; ++py) {
            uint32_t *dst = g_backbuffer + (py * pixels_per_pitch) + px;
            if (alpha == 255) {
                *dst = col_c;
            } else {
                *dst = color::blend(*dst, col_c);
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_draw_soft_shadow(int32_t x, int32_t y, int32_t w, int32_t h, int32_t spread, int32_t radius, uint8_t max_alpha) {
    if (!g_backbuffer || w <= 0 || h <= 0 || spread <= 0 || max_alpha == 0) return;

    // Slight downward elevation offset (+2 px) for realistic desktop depth
    int32_t sx = x - spread;
    int32_t sy = y - spread + 2;
    int32_t sw = w + (2 * spread);
    int32_t sh = h + (2 * spread);

    int32_t x1 = sx, y1 = sy, x2 = sx + sw, y2 = sy + sh;
    clip_bounds(x1, y1, x2, y2);
    if (x1 >= x2 || y1 >= y2) return;

    uint32_t pixels_per_pitch = g_pitch / 4;
    int32_t inner_x1 = x + radius;
    int32_t inner_x2 = x + w - radius;
    int32_t inner_y1 = y + 2 + radius;
    int32_t inner_y2 = y + 2 + h - radius;
    if (inner_x1 > inner_x2) inner_x1 = inner_x2 = x + (w / 2);
    if (inner_y1 > inner_y2) inner_y1 = inner_y2 = y + 2 + (h / 2);

    int32_t total_dist = spread + radius;
    int32_t total_dist2 = total_dist * total_dist;

    for (int32_t py = y1; py < y2; ++py) {
        uint32_t *row = g_backbuffer + (py * pixels_per_pitch);
        bool in_opaque_y = (py >= y + 2 && py < y + h);

        for (int32_t px = x1; px < x2; ++px) {
            // Skip core interior that the window itself completely covers
            if (in_opaque_y && px >= x && px < x + w) {
                continue;
            }

            // Distance to inner rounded-core box (approx via L-inf + corner L2)
            int32_t dx = 0;
            if (px < x) dx = x - px;
            else if (px >= x + w) dx = px - (x + w - 1);

            int32_t dy = 0;
            if (py < y + 2) dy = (y + 2) - py;
            else if (py >= y + 2 + h) dy = py - (y + 2 + h - 1);

            int32_t dist = (dx > dy) ? dx : dy;
            if (dx > 0 && dy > 0 && radius > 0) {
                // Fast smooth corner falloff without sqrt
                int32_t cd2 = (dx + radius) * (dx + radius) + (dy + radius) * (dy + radius);
                if (cd2 >= total_dist2) continue;
                int32_t approx = (dx * 3 + dy * 3) / 4;
                dist = (dist > approx) ? dist : approx;
            }

            if (dist >= spread) continue;
            int32_t rem = spread - dist;
            uint32_t alpha = (static_cast<uint32_t>(rem) * static_cast<uint32_t>(rem) * max_alpha) /
                             static_cast<uint32_t>(spread * spread);
            if (alpha > 0) {
                row[px] = color::blend(row[px], color::make_argb(static_cast<uint8_t>(alpha), 0, 0, 0));
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_draw_surface(const Surface *surf, int32_t dest_x, int32_t dest_y, const Rect *clip) {
    if (!g_backbuffer || !surf || !surf->pixels) return;

    int32_t clip_x1 = 0;
    int32_t clip_y1 = 0;
    int32_t clip_x2 = g_width;
    int32_t clip_y2 = g_height;
    clip_bounds(clip_x1, clip_y1, clip_x2, clip_y2);

    if (clip) {
        if (clip->x > clip_x1) clip_x1 = clip->x;
        if (clip->y > clip_y1) clip_y1 = clip->y;
        if (clip->x + clip->w < clip_x2) clip_x2 = clip->x + clip->w;
        if (clip->y + clip->h < clip_y2) clip_y2 = clip->y + clip->h;
    }

    uint32_t pixels_per_pitch = g_pitch / 4;
    uint32_t surf_pixels_per_pitch = surf->pitch / 4;

    int32_t draw_x1 = (dest_x < clip_x1) ? clip_x1 : dest_x;
    int32_t draw_y1 = (dest_y < clip_y1) ? clip_y1 : dest_y;
    int32_t draw_x2 = (dest_x + static_cast<int32_t>(surf->width) > clip_x2) ? clip_x2 : dest_x + surf->width;
    int32_t draw_y2 = (dest_y + static_cast<int32_t>(surf->height) > clip_y2) ? clip_y2 : dest_y + surf->height;

    if (draw_x1 >= draw_x2 || draw_y1 >= draw_y2) return;

    for (int32_t dy = draw_y1; dy < draw_y2; ++dy) {
        int32_t sy = dy - dest_y;
        uint32_t *dst_row = g_backbuffer + (dy * pixels_per_pitch);
        const uint32_t *src_row = surf->pixels + (sy * surf_pixels_per_pitch);

        for (int32_t dx = draw_x1; dx < draw_x2; ++dx) {
            int32_t sx = dx - dest_x;
            uint32_t pixel = src_row[sx];
            uint32_t a = pixel >> 24;
            if (a == 255) {
                dst_row[dx] = pixel;
            } else if (a > 0) {
                dst_row[dx] = color::blend(dst_row[dx], pixel);
            }
        }
    }

    expand_damage(draw_x1, draw_y1, draw_x2 - 1, draw_y2 - 1);
}

void compositor_draw_char(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg, bool transparent) {
    compositor_draw_char_scaled(x, y, c, fg, bg, transparent, 1);
}

void compositor_draw_string(int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg, bool transparent) {
    compositor_draw_string_scaled(x, y, str, fg, bg, transparent, 1);
}

void compositor_draw_char_scaled(int32_t x, int32_t y, char c, uint32_t fg, uint32_t bg, bool transparent, uint32_t scale) {
    if (!g_backbuffer || c < 0 || c > 127) return;
    if (scale == 0) scale = 1;
    if (scale > 6) scale = 6;

    int32_t s = static_cast<int32_t>(scale);
    int32_t char_w = static_cast<int32_t>(FONT_WIDTH) * s;
    int32_t char_h = static_cast<int32_t>(FONT_HEIGHT) * s;

    int32_t x1 = x, y1 = y, x2 = x + char_w, y2 = y + char_h;
    clip_bounds(x1, y1, x2, y2);
    if (x1 >= x2 || y1 >= y2) return;

    const uint8_t *glyph = &font8x16[static_cast<uint8_t>(c) * FONT_HEIGHT];
    uint32_t pixels_per_pitch = g_pitch / 4;

    if (scale == 1) {
        for (int32_t py = y1; py < y2; ++py) {
            uint8_t bits = glyph[py - y];
            uint32_t *row_ptr = g_backbuffer + (py * pixels_per_pitch);
            for (int32_t px = x1; px < x2; ++px) {
                uint32_t col = static_cast<uint32_t>(px - x);
                if (bits & (0x80 >> col)) {
                    row_ptr[px] = fg;
                } else if (!transparent) {
                    row_ptr[px] = bg;
                }
            }
        }
    } else {
        for (int32_t py = y1; py < y2; ++py) {
            uint32_t row_idx = static_cast<uint32_t>((py - y) / s);
            uint8_t bits = glyph[row_idx];
            uint32_t *row_ptr = g_backbuffer + (py * pixels_per_pitch);
            for (int32_t px = x1; px < x2; ++px) {
                uint32_t col_idx = static_cast<uint32_t>((px - x) / s);
                if (bits & (0x80 >> col_idx)) {
                    row_ptr[px] = fg;
                } else if (!transparent) {
                    row_ptr[px] = bg;
                }
            }
        }
    }

    expand_damage(x1, y1, x2 - 1, y2 - 1);
}

void compositor_draw_string_scaled(int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg, bool transparent, uint32_t scale) {
    if (!str) return;
    if (scale == 0) scale = 1;
    if (scale > 6) scale = 6;
    int32_t step_x = static_cast<int32_t>(FONT_WIDTH * scale);
    int32_t step_y = static_cast<int32_t>(FONT_HEIGHT * scale);
    int32_t cur_x = x;
    while (*str) {
        if (*str == '\n') {
            y += step_y;
            cur_x = x;
        } else {
            compositor_draw_char_scaled(cur_x, y, *str, fg, bg, transparent, scale);
            cur_x += step_x;
        }
        str++;
    }
}

void compositor_draw_icon(int32_t x, int32_t y, int32_t size, IconId icon, uint32_t fg, uint32_t accent) {
    if (size < 8) size = 8;

    switch (icon) {
        case IconId::LOGO: {
            int32_t gap = (size >= 16) ? 2 : 1;
            int32_t cell = (size - gap) / 2;
            compositor_fill_rounded_rect(x, y, cell, cell, 1, accent);
            compositor_fill_rounded_rect(x + cell + gap, y, cell, cell, 1, accent);
            compositor_fill_rounded_rect(x, y + cell + gap, cell, cell, 1, accent);
            compositor_fill_rounded_rect(x + cell + gap, y + cell + gap, cell, cell, 1, fg);
            break;
        }
        case IconId::TERMINAL: {
            compositor_fill_rounded_rect(x, y, size, size, size / 5, 0xFF161B22);
            compositor_draw_rounded_rect(x, y, size, size, size / 5, accent);
            compositor_fill_rect(x + 2, y + 2, size - 4, size / 5, 0xFF21262D);
            int32_t gx = x + size / 5;
            int32_t gy = y + size / 2 - 2;
            // ">_" prompt glyph
            compositor_fill_rect(gx, gy - 2, 2, 2, fg);
            compositor_fill_rect(gx + 2, gy, 2, 2, fg);
            compositor_fill_rect(gx, gy + 2, 2, 2, fg);
            compositor_fill_rect(gx + 6, gy + 3, size / 3, 2, accent);
            break;
        }
        case IconId::SETTINGS: {
            compositor_fill_rounded_rect(x, y, size, size, size / 5, 0xFF1F242D);
            compositor_draw_rounded_rect(x, y, size, size, size / 5, accent);
            int32_t row1 = y + size / 3;
            int32_t row2 = y + (size * 2) / 3;
            compositor_fill_rect(x + 4, row1, size - 8, 2, fg);
            compositor_fill_circle_aa(x + size / 3, row1, 3, accent);
            compositor_fill_rect(x + 4, row2, size - 8, 2, fg);
            compositor_fill_circle_aa(x + (size * 2) / 3, row2, 3, accent);
            break;
        }
        case IconId::FOLDER: {
            int32_t tab_w = (size * 2) / 5;
            compositor_fill_rounded_rect(x + 1, y + 2, tab_w, size / 4, 2, accent);
            compositor_fill_rounded_rect(x, y + size / 5, size, (size * 4) / 5, 3, fg);
            break;
        }
        case IconId::POWER: {
            int32_t r = (size / 2) - 2;
            compositor_fill_circle_aa(x + size / 2, y + size / 2, r, 0xFF2B1215);
            compositor_draw_rounded_rect(x + 2, y + 2, size - 4, size - 4, r, accent);
            compositor_fill_rect(x + (size / 2) - 1, y + 3, 2, size / 2 - 1, fg);
            break;
        }
        case IconId::CLOSE: {
            for (int32_t i = 0; i < size; ++i) {
                compositor_fill_rect(x + i, y + i, 2, 2, fg);
                compositor_fill_rect(x + size - 2 - i, y + i, 2, 2, fg);
            }
            break;
        }
        case IconId::MAXIMIZE: {
            compositor_draw_rect(x, y, size, size, fg);
            compositor_fill_rect(x, y, size, 2, fg);
            break;
        }
        case IconId::MINIMIZE: {
            compositor_fill_rect(x, y + size / 2, size, 2, fg);
            break;
        }
    }
}
