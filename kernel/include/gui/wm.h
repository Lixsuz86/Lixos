#ifndef LIXOS_WM_H
#define LIXOS_WM_H

#include <stdint.h>
#include <stdbool.h>
#include "compositor.h"
#include "theme.h"
#include "mouse.h"

constexpr uint32_t MAX_WINDOWS = 16;
constexpr int32_t  TITLEBAR_HEIGHT = 28;
constexpr int32_t  MIN_WINDOW_W = 240;
constexpr int32_t  MIN_WINDOW_H = 140;
constexpr int32_t  RESIZE_BORDER_PX = 5;
constexpr size_t   MAX_WIN_EVENTS = 32;

enum class GuiEventType : uint32_t {
    NONE = 0,
    KEY = 1,
    MOUSE_MOVE = 2,
    MOUSE_DOWN = 3,
    MOUSE_UP = 4,
    RESIZE = 5,
    CLOSE = 6
};

struct GuiEvent {
    uint32_t type;
    int32_t  x;
    int32_t  y;
    uint32_t key;
};

struct Window {
    uint32_t id;
    char     title[64];
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    Surface  surface;
    bool     active;
    bool     is_focused;
    bool     is_dragging;
    bool     is_resizing;
    uint8_t  resize_edges; // bitmask: 1=left, 2=right, 4=top, 8=bottom
    bool     minimized;
    bool     maximized;
    int32_t  drag_offset_x;
    int32_t  drag_offset_y;
    int32_t  resize_start_mouse_x;
    int32_t  resize_start_mouse_y;
    int32_t  resize_start_x;
    int32_t  resize_start_y;
    int32_t  resize_start_w;
    int32_t  resize_start_h;
    int32_t  restore_x;
    int32_t  restore_y;
    int32_t  restore_w;
    int32_t  restore_h;
    Surface  restore_surface;
    void   (*on_click)(Window *win, int32_t rel_x, int32_t rel_y);
    void   (*on_redraw)(Window *win);
    void   (*on_key)(Window *win, char c);

    // Userspace GUI IPC (Milestone 14.4)
    uint32_t owner_pid;
    uint16_t evt_head;
    uint16_t evt_tail;
    uint16_t evt_count;
    GuiEvent events[MAX_WIN_EVENTS];
};

enum class BuiltinApp : uint8_t {
    FILES = 0,
    TERMINAL = 1,
    SETTINGS = 2
};

using AppLauncherFn = Window* (*)(BuiltinApp app);

void wm_init(const ThemeConfig &theme = themes::WINDOWS_10_DARK);
void wm_register_app_launcher(AppLauncherFn fn);
Window* wm_open_builtin_app(BuiltinApp app);
Window* wm_create_window(const char *title, int32_t x, int32_t y, int32_t w, int32_t h);
Window* wm_get_window_by_id(uint32_t id);
void wm_destroy_window(Window *win);
void wm_focus_window(Window *win);
void wm_minimize_window(Window *win);
void wm_restore_window(Window *win);
void wm_toggle_maximize(Window *win);
bool wm_resize_window(Window *win, int32_t new_x, int32_t new_y, int32_t new_w, int32_t new_h);
void wm_set_theme(const ThemeConfig &theme);
void wm_apply_theme_with_snapshot(const ThemeConfig &theme);
bool wm_rollback_theme(void);
void wm_reset_default_theme(void);
const ThemeConfig& wm_get_theme(void);
void wm_mark_dirty(void);
Window* wm_find_window_by_prefix(const char *prefix);
void wm_show_toast(const char *title, const char *message, uint32_t duration_ticks = 200);

// Window Event Queue (IPC)
bool wm_push_event(Window *win, uint32_t type, int32_t x, int32_t y, uint32_t key);
bool wm_pop_event(Window *win, GuiEvent *out);

// Surface Drawing Utilities
void wm_fill_rect_surface(Surface *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void wm_draw_rect_surface(Surface *surf, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color);
void wm_draw_string_surface(Surface *surf, int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg = 0, bool transparent = true);
void wm_draw_string_scaled_surface(Surface *surf, int32_t x, int32_t y, const char *str, uint32_t fg, uint32_t bg = 0, bool transparent = true, uint32_t scale = 1);

// Render and Input Dispatch
void wm_render(void);
void wm_update(const MouseState &mouse);
bool wm_handle_key(char c);

#endif // LIXOS_WM_H
