#include "wm.h"
#include "compositor.h"
#include "theme.h"
#include "mouse.h"
#include "font.h"
#include "pmm.h"
#include "vmm.h"
#include "rtc.h"
#include "timer.h"
#include "acpi.h"
#include "string.h"
#include "kprint.h"

namespace {
    Window g_windows[MAX_WINDOWS];
    Window *g_z_order[MAX_WINDOWS];
    size_t g_window_count = 0;
    ThemeConfig g_theme = themes::WINDOWS_10_DARK;

    Window *g_dragged_window = nullptr;
    bool g_prev_left_btn = false;
    bool g_start_menu_open = false;
    bool g_scene_dirty = true;
    int32_t g_last_cursor_x = -1;
    int32_t g_last_cursor_y = -1;

    rtc_time g_cached_time = { 2026, 1, 1, 0, 0, 0 };
    uint64_t g_last_rtc_tick = 0;

    // Start menu dimensions
    constexpr int32_t START_MENU_W = 260;
    constexpr int32_t START_MENU_H = 248;
    constexpr int32_t START_ITEM_H = 34;

    void format_two_digits(char *dst, uint8_t val) {
        dst[0] = static_cast<char>('0' + ((val / 10) % 10));
        dst[1] = static_cast<char>('0' + (val % 10));
    }

    void format_time_str(char *buf, const rtc_time &t) {
        format_two_digits(buf + 0, t.hour);
        buf[2] = ':';
        format_two_digits(buf + 3, t.minute);
        buf[5] = ':';
        format_two_digits(buf + 6, t.second);
        buf[8] = '\0';
    }

    void format_date_str(char *buf, const rtc_time &t) {
        format_two_digits(buf + 0, t.day);
        buf[2] = '.';
        format_two_digits(buf + 3, t.month);
        buf[5] = '.';
        uint16_t y = t.year;
        buf[6] = static_cast<char>('0' + ((y / 1000) % 10));
        buf[7] = static_cast<char>('0' + ((y / 100) % 10));
        buf[8] = static_cast<char>('0' + ((y / 10) % 10));
        buf[9] = static_cast<char>('0' + (y % 10));
        buf[10] = '\0';
    }

    Window *find_window_by_prefix(const char *prefix) {
        size_t plen = strlen(prefix);
        for (size_t i = 0; i < MAX_WINDOWS; ++i) {
            if (g_windows[i].active && strncmp(g_windows[i].title, prefix, plen) == 0) {
                return &g_windows[i];
            }
        }
        return nullptr;
    }

    void free_surface_pages(Surface &surf) {
        if (!surf.pixels || surf.width == 0 || surf.height == 0) return;
        size_t surf_bytes = static_cast<size_t>(surf.width) * surf.height * sizeof(uint32_t);
        size_t page_count = (surf_bytes + 4095) / 4096;
        uint64_t phys = reinterpret_cast<uint64_t>(surf.pixels) - vmm_get_hhdm_offset();
        pmm_free_pages(phys, page_count);
        surf.pixels = nullptr;
    }

    void focus_top_visible_window(void) {
        for (size_t i = 0; i < g_window_count; ++i) {
            g_z_order[i]->is_focused = false;
        }
        for (int32_t i = static_cast<int32_t>(g_window_count) - 1; i >= 0; --i) {
            if (g_z_order[i] && g_z_order[i]->active && !g_z_order[i]->minimized) {
                g_z_order[i]->is_focused = true;
                break;
            }
        }
    }

    void get_start_menu_rect(int32_t sw, int32_t sh, int32_t &mx, int32_t &my) {
        (void)sw;
        if (g_theme.layout == DesktopLayout::WINDOWS_10) {
            mx = 4;
            my = sh - 40 - START_MENU_H - 4;
        } else {
            mx = 8;
            my = 30;
        }
    }

    void render_start_menu(int32_t sw, int32_t sh) {
        if (!g_start_menu_open) return;

        int32_t mx = 0, my = 0;
        get_start_menu_rect(sw, sh, mx, my);

        // Shadow + body
        compositor_fill_rect(mx - 2, my - 2, START_MENU_W + 4, START_MENU_H + 4, 0x55000000);
        compositor_fill_rect(mx, my, START_MENU_W, START_MENU_H, g_theme.panel_bg);
        compositor_draw_rect(mx, my, START_MENU_W, START_MENU_H, g_theme.accent_color);

        // Header
        compositor_fill_rect(mx + 1, my + 1, START_MENU_W - 2, 32, g_theme.titlebar_active_bg);
        compositor_draw_string(mx + 12, my + 9, "LixOS Start Menu", g_theme.accent_color, 0, true);

        const char *items[6] = {
            "> LixOS Terminal (Ring 3)",
            "> LixOS System Settings",
            "Theme: Windows 10 Dark",
            "Theme: macOS Monterey",
            "Theme: Cyberpunk Gold",
            "Power Off (ACPI)"
        };
        uint32_t item_colors[6] = {
            0xFFFFFFFF,
            0xFFFFFFFF,
            0xFF58A6FF,
            0xFF3FB950,
            0xFFFFBE0B,
            0xFFFF6B6B
        };

        for (int i = 0; i < 6; ++i) {
            int32_t iy = my + 38 + (i * START_ITEM_H);
            compositor_fill_rect(mx + 8, iy, START_MENU_W - 16, START_ITEM_H - 4, 0xFF282C34);
            compositor_draw_string(mx + 16, iy + 7, items[i], item_colors[i], 0, true);
        }
    }
}

void wm_init(const ThemeConfig &theme) {
    g_theme = theme;
    g_window_count = 0;
    g_dragged_window = nullptr;
    g_prev_left_btn = false;
    g_start_menu_open = false;
    g_scene_dirty = true;
    g_last_cursor_x = -1;
    g_last_cursor_y = -1;

    g_cached_time = rtc_read_time();
    g_last_rtc_tick = timer_get_ticks();

    for (size_t i = 0; i < MAX_WINDOWS; ++i) {
        memset(&g_windows[i], 0, sizeof(Window));
        g_windows[i].active = false;
        g_windows[i].id = static_cast<uint32_t>(i + 1);
        g_z_order[i] = nullptr;
    }

    kprintf("[ OK ] Window Manager Initialized (Layout: %s, Theme: '%s')\n",
            (g_theme.layout == DesktopLayout::WINDOWS_10) ? "Windows 10 Classic" : "macOS-esque GNOME Dock",
            g_theme.name);
}

void wm_mark_dirty(void) {
    g_scene_dirty = true;
}

void wm_set_theme(const ThemeConfig &theme) {
    g_theme = theme;
    for (size_t i = 0; i < g_window_count; ++i) {
        Window *w = g_z_order[i];
        if (w && w->active && w->on_redraw) {
            w->on_redraw(w);
        }
    }
    g_scene_dirty = true;
    compositor_damage_all();
}

const ThemeConfig& wm_get_theme(void) {
    return g_theme;
}

void wm_focus_window(Window *win) {
    if (!win || !win->active) return;

    win->minimized = false;

    size_t win_idx = 0;
    bool found = false;
    for (size_t i = 0; i < g_window_count; ++i) {
        if (g_z_order[i] == win) {
            win_idx = i;
            found = true;
            break;
        }
    }

    if (!found) return;

    for (size_t i = win_idx; i < g_window_count - 1; ++i) {
        g_z_order[i] = g_z_order[i + 1];
        g_z_order[i]->is_focused = false;
    }

    g_z_order[g_window_count - 1] = win;
    win->is_focused = true;
    g_scene_dirty = true;
    compositor_damage_all();
}

void wm_minimize_window(Window *win) {
    if (!win || !win->active) return;
    win->minimized = true;
    win->is_focused = false;
    if (g_dragged_window == win) {
        g_dragged_window = nullptr;
        win->is_dragging = false;
    }
    focus_top_visible_window();
    g_scene_dirty = true;
    compositor_damage_all();
}

void wm_restore_window(Window *win) {
    if (!win || !win->active) return;
    win->minimized = false;
    wm_focus_window(win);
}

void wm_toggle_maximize(Window *win) {
    if (!win || !win->active) return;

    int32_t sw = static_cast<int32_t>(compositor_get_width());
    int32_t sh = static_cast<int32_t>(compositor_get_height());
    if (sw <= 0 || sh <= 0) return;

    if (!win->maximized) {
        int32_t new_x = 0;
        int32_t new_y = (g_theme.layout == DesktopLayout::WINDOWS_10) ? TITLEBAR_HEIGHT : (28 + TITLEBAR_HEIGHT);
        int32_t new_w = sw;
        int32_t new_h = (g_theme.layout == DesktopLayout::WINDOWS_10)
                            ? (sh - 40 - TITLEBAR_HEIGHT)
                            : (sh - 28 - 74 - TITLEBAR_HEIGHT);
        if (new_h <= 0) return;

        size_t surf_bytes = static_cast<size_t>(new_w) * new_h * sizeof(uint32_t);
        size_t page_count = (surf_bytes + 4095) / 4096;
        uint64_t phys = pmm_alloc_pages(page_count);
        if (!phys) return;

        win->restore_x = win->x;
        win->restore_y = win->y;
        win->restore_w = win->w;
        win->restore_h = win->h;
        win->restore_surface = win->surface;

        Surface max_surf{};
        max_surf.pixels = reinterpret_cast<uint32_t *>(phys + vmm_get_hhdm_offset());
        max_surf.width  = static_cast<uint32_t>(new_w);
        max_surf.height = static_cast<uint32_t>(new_h);
        max_surf.pitch  = static_cast<uint32_t>(new_w) * sizeof(uint32_t);

        // Fill background and copy existing window content into top-left
        wm_fill_rect_surface(&max_surf, 0, 0, new_w, new_h, g_theme.window_bg);
        int32_t copy_w = (win->restore_w < new_w) ? win->restore_w : new_w;
        int32_t copy_h = (win->restore_h < new_h) ? win->restore_h : new_h;
        for (int32_t py = 0; py < copy_h; ++py) {
            memcpy(max_surf.pixels + (py * new_w),
                   win->restore_surface.pixels + (py * (win->restore_surface.pitch / 4)),
                   static_cast<size_t>(copy_w) * sizeof(uint32_t));
        }

        win->surface = max_surf;
        win->x = new_x;
        win->y = new_y;
        win->w = new_w;
        win->h = new_h;
        win->maximized = true;
    } else {
        free_surface_pages(win->surface);
        win->surface = win->restore_surface;
        win->restore_surface.pixels = nullptr;
        win->x = win->restore_x;
        win->y = win->restore_y;
        win->w = win->restore_w;
        win->h = win->restore_h;
        win->maximized = false;
    }

    if (win->on_redraw) {
        win->on_redraw(win);
    }
    wm_focus_window(win);
}

Window* wm_create_window(const char *title, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (g_window_count >= MAX_WINDOWS) {
        kprintf("[WM] Error: Maximum windows limit reached!\n");
        return nullptr;
    }

    Window *win = nullptr;
    for (size_t i = 0; i < MAX_WINDOWS; ++i) {
        if (!g_windows[i].active) {
            win = &g_windows[i];
            break;
        }
    }

    if (!win) return nullptr;

    uint32_t id = win->id;
    memset(win, 0, sizeof(Window));
    win->id = id;
    win->active = true;
    win->x = x;
    win->y = y;
    win->w = w;
    win->h = h;
    win->is_focused = true;

    const char *t = (title != nullptr) ? title : "Window";
    strncpy(win->title, t, sizeof(win->title) - 1);
    win->title[sizeof(win->title) - 1] = '\0';

    size_t surf_bytes = static_cast<size_t>(w) * h * sizeof(uint32_t);
    size_t page_count = (surf_bytes + 4095) / 4096;
    uint64_t phys = pmm_alloc_pages(page_count);
    if (!phys) {
        kprintf("[WM] Error: Failed to allocate window surface memory!\n");
        win->active = false;
        return nullptr;
    }

    win->surface.pixels = reinterpret_cast<uint32_t *>(phys + vmm_get_hhdm_offset());
    win->surface.width = static_cast<uint32_t>(w);
    win->surface.height = static_cast<uint32_t>(h);
    win->surface.pitch = static_cast<uint32_t>(w) * sizeof(uint32_t);

    wm_fill_rect_surface(&win->surface, 0, 0, w, h, g_theme.window_bg);

    g_z_order[g_window_count] = win;
    g_window_count++;

    wm_focus_window(win);

    kprintf("[ OK ] Window Created: ID %u ('%s') at (%d, %d), size %dx%d\n",
            win->id, win->title, x, y, w, h);
    return win;
}

void wm_destroy_window(Window *win) {
    if (!win || !win->active) return;

    win->active = false;
    if (g_dragged_window == win) {
        g_dragged_window = nullptr;
    }

    free_surface_pages(win->surface);
    if (win->maximized && win->restore_surface.pixels) {
        free_surface_pages(win->restore_surface);
    }

    size_t remove_idx = 0;
    for (size_t i = 0; i < g_window_count; ++i) {
        if (g_z_order[i] == win) {
            remove_idx = i;
            break;
        }
    }

    for (size_t i = remove_idx; i < g_window_count - 1; ++i) {
        g_z_order[i] = g_z_order[i + 1];
    }
    g_window_count--;
    g_z_order[g_window_count] = nullptr;

    focus_top_visible_window();
    g_scene_dirty = true;
    compositor_damage_all();
}

static void render_windows_10_taskbar(int32_t sw, int32_t sh) {
    int32_t bar_h = 40;
    int32_t bar_y = sh - bar_h;

    compositor_fill_rect(0, bar_y, sw, bar_h, g_theme.panel_bg);
    compositor_fill_rect(0, bar_y, sw, 1, 0xFF333333);

    // Start Button
    int32_t start_btn_w = 48;
    uint32_t start_bg = g_start_menu_open ? 0xFF3A3A3A : 0xFF252525;
    compositor_fill_rect(0, bar_y + 1, start_btn_w, bar_h - 1, start_bg);

    int32_t logo_x = 16;
    int32_t logo_y = bar_y + 12;
    uint32_t logo_col = g_theme.accent_color;
    compositor_fill_rect(logo_x, logo_y, 7, 7, logo_col);
    compositor_fill_rect(logo_x + 9, logo_y, 7, 7, logo_col);
    compositor_fill_rect(logo_x, logo_y + 9, 7, 7, logo_col);
    compositor_fill_rect(logo_x + 9, logo_y + 9, 7, 7, logo_col);

    // Window Tabs (iterate fixed slot order so tab positions stay stable when z-order changes!)
    int32_t tab_x = 56;
    for (size_t i = 0; i < MAX_WINDOWS; ++i) {
        Window *w = &g_windows[i];
        if (!w->active) continue;

        int32_t tab_w = 180;
        uint32_t tab_bg = (w->is_focused && !w->minimized) ? 0xFF383838 : 0xFF2A2A2A;
        compositor_fill_rect(tab_x, bar_y + 4, tab_w, bar_h - 8, tab_bg);

        if (!w->minimized) {
            uint32_t ind_col = w->is_focused ? g_theme.accent_color : 0xFF6E7681;
            compositor_fill_rect(tab_x, bar_y + bar_h - 2, tab_w, 2, ind_col);
        }

        // Safely truncate title to 20 chars (160 px) inside 180 px tab
        char short_title[21];
        strncpy(short_title, w->title, 20);
        short_title[20] = '\0';
        if (strlen(w->title) > 20) {
            short_title[18] = '.';
            short_title[19] = '.';
        }
        compositor_draw_string(tab_x + 8, bar_y + 12, short_title, 0xFFFFFFFF, 0, true);
        tab_x += tab_w + 4;
    }

    // System Tray: Live Clock & Date (2 stacked lines)
    char time_buf[16];
    char date_buf[16];
    format_time_str(time_buf, g_cached_time);
    format_date_str(date_buf, g_cached_time);

    compositor_draw_string(sw - 96, bar_y + 4, time_buf, 0xFFFFFFFF, 0, true);
    compositor_draw_string(sw - 104, bar_y + 20, date_buf, 0xFFD1D5DB, 0, true);
}

static void render_macos_gnome_layout(int32_t sw, int32_t sh) {
    int32_t top_h = 28;
    compositor_fill_rect(0, 0, sw, top_h, g_theme.panel_bg);
    compositor_fill_rect(0, top_h - 1, sw, 1, 0xFF374151);

    if (g_start_menu_open) {
        compositor_fill_rect(4, 2, 56, top_h - 4, g_theme.accent_color);
    }

    compositor_draw_string(14, 6, "LixOS", 0xFFFFFFFF, 0, true);
    compositor_draw_string(68, 6, "File", 0xFFD1D5DB, 0, true);
    compositor_draw_string(114, 6, "Edit", 0xFFD1D5DB, 0, true);
    compositor_draw_string(160, 6, "View", 0xFFD1D5DB, 0, true);
    compositor_draw_string(206, 6, "Window", 0xFFD1D5DB, 0, true);
    compositor_draw_string(268, 6, "Help", 0xFFD1D5DB, 0, true);

    // Live Date & Clock in right status tray
    char time_buf[16];
    char date_buf[16];
    format_time_str(time_buf, g_cached_time);
    format_date_str(date_buf, g_cached_time);

    char tray_buf[40];
    strcpy(tray_buf, date_buf);
    strcat(tray_buf, "  ");
    strcat(tray_buf, time_buf);
    compositor_draw_string(sw - 176, 6, tray_buf, 0xFFE5E7EB, 0, true);

    // Bottom Floating Dock
    int32_t dock_w = 340;
    int32_t dock_h = 58;
    int32_t dock_x = (sw - dock_w) / 2;
    int32_t dock_y = sh - dock_h - 12;

    compositor_fill_rect(dock_x, dock_y, dock_w, dock_h, 0xCC1E293B);
    compositor_draw_rect(dock_x, dock_y, dock_w, dock_h, 0xFF475569);

    const char *dock_apps[] = { "Files", "Terminal", "Settings", "Browser", "Editor" };
    uint32_t dock_colors[] = { 0xFF0284C7, 0xFF10B981, 0xFFF59E0B, 0xFF6366F1, 0xFFEC4899 };

    for (int i = 0; i < 5; ++i) {
        int32_t icon_x = dock_x + 16 + (i * 64);
        int32_t icon_y = dock_y + 8;
        compositor_fill_rect(icon_x, icon_y, 42, 42, dock_colors[i]);
        compositor_draw_rect(icon_x, icon_y, 42, 42, 0xFFFFFFFF);
        compositor_draw_char(icon_x + 17, icon_y + 13, dock_apps[i][0], 0xFFFFFFFF, 0, true);
        compositor_fill_rect(icon_x + 18, dock_y + dock_h - 5, 6, 3, 0xFFFFFFFF);
    }
}

void wm_render(void) {
    if (!compositor_is_available()) return;

    int32_t sw = static_cast<int32_t>(compositor_get_width());
    int32_t sh = static_cast<int32_t>(compositor_get_height());

    // 1. Desktop background
    compositor_fill_rect(0, 0, sw, sh, g_theme.desktop_bg);
    compositor_draw_string(sw - 360, sh - 60, "LixOS v2.0 Enterprise Desktop", 0x40FFFFFF, 0, true);

    // 2. Windows in Z-order
    for (size_t i = 0; i < g_window_count; ++i) {
        Window *w = g_z_order[i];
        if (!w || !w->active || w->minimized) continue;

        compositor_fill_rect(w->x - 4, w->y - TITLEBAR_HEIGHT - 4, w->w + 8, w->h + TITLEBAR_HEIGHT + 8, 0x33000000);

        uint32_t tb_bg = w->is_focused ? g_theme.titlebar_active_bg : g_theme.titlebar_inactive_bg;
        compositor_fill_rect(w->x, w->y - TITLEBAR_HEIGHT, w->w, TITLEBAR_HEIGHT, tb_bg);

        if (w->is_focused) {
            compositor_fill_rect(w->x, w->y - TITLEBAR_HEIGHT, w->w, 2, g_theme.accent_color);
        }

        int32_t title_x = (g_theme.layout == DesktopLayout::WINDOWS_10) ? (w->x + 10) : (w->x + 64);
        compositor_draw_string(title_x, w->y - TITLEBAR_HEIGHT + 7, w->title, g_theme.titlebar_fg, 0, true);

        if (g_theme.layout == DesktopLayout::WINDOWS_10) {
            int32_t btn_y = w->y - TITLEBAR_HEIGHT + 4;
            int32_t btn_h = 20;

            int32_t close_x = w->x + w->w - 28;
            compositor_fill_rect(close_x, btn_y, 24, btn_h, 0xFFE81123);
            compositor_draw_string(close_x + 8, btn_y + 2, "X", 0xFFFFFFFF, 0, true);

            int32_t max_x = close_x - 28;
            compositor_fill_rect(max_x, btn_y, 24, btn_h, 0xFF3E3E3E);
            compositor_draw_rect(max_x + 6, btn_y + 5, 12, 10, 0xFFCCCCCC);

            int32_t min_x = max_x - 28;
            compositor_fill_rect(min_x, btn_y, 24, btn_h, 0xFF3E3E3E);
            compositor_fill_rect(min_x + 6, btn_y + 10, 12, 2, 0xFFCCCCCC);
        } else {
            int32_t dot_y = w->y - TITLEBAR_HEIGHT + 8;
            compositor_fill_rect(w->x + 10, dot_y, 11, 11, 0xFFFF5F56); // Red Close
            compositor_fill_rect(w->x + 26, dot_y, 11, 11, 0xFFFFBD2E); // Yellow Min
            compositor_fill_rect(w->x + 42, dot_y, 11, 11, 0xFF27C93F); // Green Max
        }

        compositor_draw_surface(&w->surface, w->x, w->y);
        compositor_draw_rect(w->x, w->y - TITLEBAR_HEIGHT, w->w, w->h + TITLEBAR_HEIGHT, g_theme.border_color);
    }

    // 3. Taskbar / Top Bar + Dock + Start Menu
    if (g_theme.layout == DesktopLayout::WINDOWS_10) {
        render_windows_10_taskbar(sw, sh);
    } else {
        render_macos_gnome_layout(sw, sh);
    }
    render_start_menu(sw, sh);

    // 4. Snapshot clean scene (without cursor) for fast cursor-only updates
    compositor_save_scene();

    // 5. Render Mouse Cursor and present
    MouseState m = mouse_get_state();
    mouse_draw_cursor(m.x, m.y);
    compositor_present();

    g_last_cursor_x = m.x;
    g_last_cursor_y = m.y;
    g_scene_dirty = false;
}

static bool handle_start_menu_click(int32_t mx_click, int32_t my_click, int32_t sw, int32_t sh) {
    if (!g_start_menu_open) return false;

    int32_t mx = 0, my = 0;
    get_start_menu_rect(sw, sh, mx, my);

    if (mx_click < mx || mx_click >= mx + START_MENU_W ||
        my_click < my || my_click >= my + START_MENU_H) {
        return false;
    }

    for (int i = 0; i < 6; ++i) {
        int32_t iy = my + 38 + (i * START_ITEM_H);
        if (mx_click >= mx + 8 && mx_click < mx + START_MENU_W - 8 &&
            my_click >= iy && my_click < iy + START_ITEM_H - 4) {
            g_start_menu_open = false;
            g_scene_dirty = true;
            if (i == 0) {
                Window *t = find_window_by_prefix("LixOS Terminal");
                if (t) wm_restore_window(t);
            } else if (i == 1) {
                Window *s = find_window_by_prefix("LixOS System Settings");
                if (s) wm_restore_window(s);
            } else if (i == 2) {
                wm_set_theme(themes::WINDOWS_10_DARK);
            } else if (i == 3) {
                wm_set_theme(themes::MACOS_DARK);
            } else if (i == 4) {
                wm_set_theme(themes::CYBERPUNK_GOLD);
            } else if (i == 5) {
                acpi_shutdown();
            }
            return true;
        }
    }
    return true;
}

static bool handle_shell_chrome_click(int32_t cx, int32_t cy, int32_t sw, int32_t sh) {
    if (g_theme.layout == DesktopLayout::WINDOWS_10) {
        int32_t bar_y = sh - 40;
        if (cy < bar_y) return false;

        // Start button
        if (cx >= 0 && cx < 48) {
            g_start_menu_open = !g_start_menu_open;
            g_scene_dirty = true;
            compositor_damage_all();
            return true;
        }

        // Window tabs
        int32_t tab_x = 56;
        for (size_t i = 0; i < MAX_WINDOWS; ++i) {
            Window *w = &g_windows[i];
            if (!w->active) continue;
            int32_t tab_w = 180;
            if (cx >= tab_x && cx < tab_x + tab_w) {
                g_start_menu_open = false;
                if (w->minimized) {
                    wm_restore_window(w);
                } else if (w->is_focused) {
                    wm_minimize_window(w);
                } else {
                    wm_focus_window(w);
                }
                return true;
            }
            tab_x += tab_w + 4;
        }
        return true;
    } else {
        // macOS top bar "LixOS" button
        if (cy < 28) {
            if (cx >= 0 && cx < 64) {
                g_start_menu_open = !g_start_menu_open;
                g_scene_dirty = true;
                compositor_damage_all();
            }
            return true;
        }

        // macOS floating dock
        int32_t dock_w = 340;
        int32_t dock_h = 58;
        int32_t dock_x = (sw - dock_w) / 2;
        int32_t dock_y = sh - dock_h - 12;
        if (cx >= dock_x && cx < dock_x + dock_w && cy >= dock_y && cy < dock_y + dock_h) {
            g_start_menu_open = false;
            for (int i = 0; i < 5; ++i) {
                int32_t icon_x = dock_x + 16 + (i * 64);
                int32_t icon_y = dock_y + 8;
                if (cx >= icon_x && cx < icon_x + 42 && cy >= icon_y && cy < icon_y + 42) {
                    if (i == 1) {
                        Window *t = find_window_by_prefix("LixOS Terminal");
                        if (t) wm_restore_window(t);
                    } else if (i == 2) {
                        Window *s = find_window_by_prefix("LixOS System Settings");
                        if (s) wm_restore_window(s);
                    }
                    break;
                }
            }
            g_scene_dirty = true;
            return true;
        }
    }
    return false;
}

void wm_update(const MouseState &mouse) {
    // 1. Poll live CMOS RTC periodically and redraw only when second/date changes
    uint64_t now_tick = timer_get_ticks();
    if (now_tick - g_last_rtc_tick >= 10) {
        g_last_rtc_tick = now_tick;
        rtc_time t = rtc_read_time();
        if (t.second != g_cached_time.second || t.minute != g_cached_time.minute ||
            t.hour != g_cached_time.hour || t.day != g_cached_time.day ||
            t.month != g_cached_time.month || t.year != g_cached_time.year) {
            g_cached_time = t;
            g_scene_dirty = true;
            compositor_damage_all();
        }
    }

    int32_t sw = static_cast<int32_t>(compositor_get_width());
    int32_t sh = static_cast<int32_t>(compositor_get_height());
    bool left_pressed = mouse.left_btn && !g_prev_left_btn;

    // 2. Dragging in progress
    if (g_dragged_window != nullptr) {
        if (mouse.left_btn) {
            int32_t new_x = mouse.x - g_dragged_window->drag_offset_x;
            int32_t new_y = mouse.y - g_dragged_window->drag_offset_y;
            if (new_y < TITLEBAR_HEIGHT) new_y = TITLEBAR_HEIGHT;
            if (new_x != g_dragged_window->x || new_y != g_dragged_window->y) {
                g_dragged_window->x = new_x;
                g_dragged_window->y = new_y;
                g_scene_dirty = true;
                compositor_damage_all();
            }
        } else {
            g_dragged_window->is_dragging = false;
            g_dragged_window = nullptr;
        }
    } else if (left_pressed) {
        bool handled = false;

        // Check Start menu first (highest overlay)
        if (g_start_menu_open) {
            handled = handle_start_menu_click(mouse.x, mouse.y, sw, sh);
        }

        // Check Taskbar / Top Bar / Dock
        if (!handled) {
            handled = handle_shell_chrome_click(mouse.x, mouse.y, sw, sh);
        }

        // Close Start menu if user clicked elsewhere
        if (!handled && g_start_menu_open) {
            g_start_menu_open = false;
            g_scene_dirty = true;
            compositor_damage_all();
        }

        // Hit-test visible windows from top to bottom
        if (!handled) {
            for (int32_t i = static_cast<int32_t>(g_window_count) - 1; i >= 0; --i) {
                Window *w = g_z_order[i];
                if (!w || !w->active || w->minimized) continue;

                // Titlebar hit
                if (mouse.x >= w->x && mouse.x < w->x + w->w &&
                    mouse.y >= w->y - TITLEBAR_HEIGHT && mouse.y < w->y) {

                    if (g_theme.layout == DesktopLayout::WINDOWS_10) {
                        int32_t close_x = w->x + w->w - 28;
                        int32_t max_x   = close_x - 28;
                        int32_t min_x   = max_x - 28;

                        if (mouse.x >= close_x && mouse.x < close_x + 24) {
                            wm_destroy_window(w);
                            break;
                        } else if (mouse.x >= max_x && mouse.x < max_x + 24) {
                            wm_toggle_maximize(w);
                            break;
                        } else if (mouse.x >= min_x && mouse.x < min_x + 24) {
                            wm_minimize_window(w);
                            break;
                        }
                    } else {
                        int32_t dot_y = w->y - TITLEBAR_HEIGHT + 8;
                        if (mouse.y >= dot_y - 2 && mouse.y <= dot_y + 13) {
                            if (mouse.x >= w->x + 8 && mouse.x <= w->x + 23) {
                                wm_destroy_window(w);
                                break;
                            } else if (mouse.x >= w->x + 24 && mouse.x <= w->x + 39) {
                                wm_minimize_window(w);
                                break;
                            } else if (mouse.x >= w->x + 40 && mouse.x <= w->x + 55) {
                                wm_toggle_maximize(w);
                                break;
                            }
                        }
                    }

                    wm_focus_window(w);
                    if (!w->maximized) {
                        w->is_dragging = true;
                        w->drag_offset_x = mouse.x - w->x;
                        w->drag_offset_y = mouse.y - w->y;
                        g_dragged_window = w;
                    }
                    break;
                }

                // Window body hit
                if (mouse.x >= w->x && mouse.x < w->x + w->w &&
                    mouse.y >= w->y && mouse.y < w->y + w->h) {
                    int32_t rel_x = mouse.x - w->x;
                    int32_t rel_y = mouse.y - w->y;
                    wm_focus_window(w);
                    if (w->on_click) {
                        w->on_click(w, rel_x, rel_y);
                    }
                    break;
                }
            }
        }
    }

    g_prev_left_btn = mouse.left_btn;

    // 3. Render only what changed
    if (g_scene_dirty) {
        wm_render();
    } else if (mouse.x != g_last_cursor_x || mouse.y != g_last_cursor_y) {
        if (g_last_cursor_x >= 0 && g_last_cursor_y >= 0) {
            compositor_restore_rect(g_last_cursor_x, g_last_cursor_y, 12, 18);
        }
        mouse_draw_cursor(mouse.x, mouse.y);
        compositor_present();
        g_last_cursor_x = mouse.x;
        g_last_cursor_y = mouse.y;
    }
}

bool wm_handle_key(char c) {
    if (g_window_count == 0) return false;
    Window *focused = g_z_order[g_window_count - 1];
    if (focused && focused->active && !focused->minimized && focused->is_focused && focused->on_key) {
        focused->on_key(focused, c);
        return true;
    }
    return false;
}

void wm_fill_rect_surface(Surface *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (!surf || !surf->pixels || w <= 0 || h <= 0) return;

    int32_t x1 = (x < 0) ? 0 : x;
    int32_t y1 = (y < 0) ? 0 : y;
    int32_t x2 = (x + w > static_cast<int32_t>(surf->width)) ? static_cast<int32_t>(surf->width) : x + w;
    int32_t y2 = (y + h > static_cast<int32_t>(surf->height)) ? static_cast<int32_t>(surf->height) : y + h;

    if (x1 >= x2 || y1 >= y2) return;

    uint32_t stride = surf->pitch / 4;
    for (int32_t py = y1; py < y2; ++py) {
        uint32_t *row = surf->pixels + (py * stride);
        for (int32_t px = x1; px < x2; ++px) {
            row[px] = color;
        }
    }
}

void wm_draw_rect_surface(Surface *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    wm_fill_rect_surface(surf, x, y, w, 1, color);
    wm_fill_rect_surface(surf, x, y + h - 1, w, 1, color);
    wm_fill_rect_surface(surf, x, y, 1, h, color);
    wm_fill_rect_surface(surf, x + w - 1, y, 1, h, color);
}

void wm_draw_string_surface(Surface *surf, int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg, bool transparent) {
    if (!surf || !surf->pixels || !str) return;

    uint32_t stride = surf->pitch / 4;
    int32_t cur_x = x;
    int32_t cur_y = y;

    while (*str) {
        if (*str == '\n') {
            cur_y += FONT_HEIGHT;
            cur_x = x;
        } else {
            char c = *str;
            if (c >= 0 && c <= 127) {
                const uint8_t *glyph = &font8x16[static_cast<uint8_t>(c) * FONT_HEIGHT];
                for (uint32_t r = 0; r < FONT_HEIGHT; ++r) {
                    int32_t py = cur_y + r;
                    if (py < 0 || py >= static_cast<int32_t>(surf->height)) continue;

                    uint8_t bits = glyph[r];
                    uint32_t *row = surf->pixels + (py * stride);

                    for (uint32_t col = 0; col < FONT_WIDTH; ++col) {
                        int32_t px = cur_x + col;
                        if (px < 0 || px >= static_cast<int32_t>(surf->width)) continue;

                        if (bits & (0x80 >> col)) {
                            row[px] = fg;
                        } else if (!transparent) {
                            row[px] = bg;
                        }
                    }
                }
            }
            cur_x += FONT_WIDTH;
        }
        str++;
    }
}
