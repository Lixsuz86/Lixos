#ifndef LIXOS_THEME_H
#define LIXOS_THEME_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum class DesktopLayout : uint32_t {
    WINDOWS_10 = 0, // Bottom taskbar, start button, system tray, right window controls
    MACOS_DOCK = 1  // Top menu bar, bottom-center floating rounded dock, left window controls
};

enum class WallpaperStyle : uint32_t {
    SOLID          = 0,
    GRADIENT_OCEAN = 1,
    GRID_CYBER     = 2,
    SUNSET_AURORA  = 3,
    CUSTOM_ASSET   = 4
};

struct ThemeConfig {
    char           name[32];
    uint32_t       accent_color;
    uint32_t       desktop_bg;
    uint32_t       window_bg;
    uint32_t       titlebar_active_bg;
    uint32_t       titlebar_inactive_bg;
    uint32_t       titlebar_fg;
    uint32_t       panel_bg;
    uint32_t       border_color;
    DesktopLayout  layout;
    WallpaperStyle wallpaper_style;
    uint32_t       wallpaper_color2;
    uint32_t       corner_radius;
    uint8_t        shadow_alpha;
    uint8_t        panel_opacity;
};

// Available Preset Themes
namespace themes {
    // 1. Windows 10 Dark Modern (Default)
    constexpr ThemeConfig WINDOWS_10_DARK = {
        "Windows 10 Dark",
        0xFF0078D4, // Windows Blue
        0xFF0D1117, // Deep Dark Desktop
        0xFF1E1E1E, // Dark Gray Window Body
        0xFF2D2D2D, // Active Titlebar
        0xFF202020, // Inactive Titlebar
        0xFFFFFFFF, // White Title Text
        0xFF1F1F1F, // Taskbar Dark
        0xFF333333, // Window Border
        DesktopLayout::WINDOWS_10,
        WallpaperStyle::GRADIENT_OCEAN,
        0xFF091B32, // Deep Navy bottom gradient
        4,          // Soft corners
        95,         // Window drop shadow
        245         // Panel opacity
    };

    // 2. macOS Monterey Style (Second Choice)
    constexpr ThemeConfig MACOS_DARK = {
        "macOS Monterey Dark",
        0xFF388BFD, // macOS Blue
        0xFF111827, // Slate Navy Desktop
        0xFF1F2937, // Window Body
        0xFF283548, // Header Bar
        0xFF1E2633, // Inactive Header
        0xFFF3F4F6, // Title Text
        0xE61E293B, // Semi-transparent Topbar/Dock
        0xFF374151, // Window Border
        DesktopLayout::MACOS_DOCK,
        WallpaperStyle::SUNSET_AURORA,
        0xFF3B1D5E, // Purple Aurora gradient
        10,         // Rounded corners
        115,        // Deeper shadow
        215         // Translucent panel
    };

    // 3. Cyberpunk Gold
    constexpr ThemeConfig CYBERPUNK_GOLD = {
        "Cyberpunk Gold",
        0xFFFFBE0B, // Neon Gold
        0xFF080708, // Pitch Black
        0xFF141414, // Dark Gray
        0xFF262626, // Titlebar
        0xFF181818, // Inactive
        0xFFFFBE0B, // Gold Text
        0xFF1A1A1A, // Panel
        0xFFFFBE0B, // Border
        DesktopLayout::WINDOWS_10,
        WallpaperStyle::GRID_CYBER,
        0xFF241236, // Cyber violet grid glow
        0,          // Sharp corners
        120,
        250
    };
}

// =============================================================================
// Milestone 11.5 & 15.2: Shareable Theme Packages (.lixtheme v1 & v2)
// =============================================================================

constexpr char     LIXTHEME_MAGIC[8]    = {'L', 'I', 'X', 'T', 'H', 'M', '0', '1'};
constexpr char     LIXTHEME_MAGIC_V2[8] = {'L', 'I', 'X', 'T', 'H', 'M', '0', '2'};
constexpr uint32_t LIXTHEME_VERSION     = 1;
constexpr uint32_t LIXTHEME_VERSION_V2  = 2;
constexpr size_t   LIXTHEME_MAX_ASSETS  = 8;
constexpr size_t   LIXTHEME_MAX_PKG_SIZE = 128 * 1024; // 128 KB max package size

enum class LixAssetType : uint32_t {
    BITMAP_FONT    = 1,   // 8x16 font table (4096 bytes)
    ICON_ARGB      = 2,   // uint32_t w, uint32_t h + ARGB pixels
    CURSOR_ARGB    = 3,   // uint32_t w, uint32_t h + ARGB pixels
    WALLPAPER_ARGB = 4    // uint32_t w, uint32_t h + passive ARGB tile pixels
};

struct __attribute__((packed)) LixThemeAssetEntry {
    char         name[32];     // Asset identifier e.g. "font8x16"
    uint32_t     type;         // LixAssetType
    uint32_t     offset;       // Byte offset from start of package
    uint32_t     size;         // Size of asset in bytes
};

struct __attribute__((packed)) LixThemeHeader {
    char     magic[8];              // "LIXTHM01"
    char     name[32];              // Display name e.g. "Cyberpunk Gold"
    char     author[32];            // Theme creator / author
    uint32_t version;               // 1
    uint32_t layout;                // 0 = Windows 10, 1 = macOS Dock
    uint32_t accent_color;          // ARGB
    uint32_t desktop_bg;            // ARGB
    uint32_t window_bg;             // ARGB
    uint32_t titlebar_active_bg;    // ARGB
    uint32_t titlebar_inactive_bg;  // ARGB
    uint32_t titlebar_fg;           // ARGB
    uint32_t panel_bg;              // ARGB
    uint32_t border_color;          // ARGB
    uint32_t asset_count;           // Number of embedded assets (<= LIXTHEME_MAX_ASSETS)
    uint32_t total_size;            // Total size of package in bytes
    uint32_t checksum;              // Additive 32-bit checksum of payload
};

struct __attribute__((packed)) LixThemeHeaderV2 {
    LixThemeHeader base;            // base.magic = "LIXTHM02", base.version = 2
    uint32_t       wallpaper_style; // WallpaperStyle
    uint32_t       wallpaper_color2;// Secondary wallpaper gradient color
    uint32_t       corner_radius;   // 0..16
    uint8_t        shadow_alpha;    // 0..180
    uint8_t        panel_opacity;   // 128..255
    uint16_t       reserved;
};

// Passive wallpaper pixel tile storage (loaded from .lixtheme v2)
bool theme_set_wallpaper_tile(const uint32_t *pixels, uint32_t w, uint32_t h);
void theme_clear_wallpaper_tile(void);
const uint32_t* theme_get_wallpaper_tile(uint32_t &out_w, uint32_t &out_h);

// Security validator: Verifies package contains ONLY passive data and no executable code/scripts
bool theme_validate_security(const uint8_t *data, size_t size, const char **out_reason);

// Export v1 (.lixtheme LIXTHM01) or v2 (.lixtheme LIXTHM02 with cursor + wallpaper assets)
int theme_export_package(const char *filepath, const ThemeConfig &theme, const char *author, bool bundle_font = true);
int theme_export_package_v2(const char *filepath, const ThemeConfig &theme, const char *author,
                            bool bundle_font = true, bool bundle_cursor = true, bool bundle_wallpaper = true);

// Import and validate .lixtheme package (v1 or v2) from VFS with passive-data security enforcement
int theme_import_package(const char *filepath, ThemeConfig *out_theme);

// Import and apply to Window Manager with automatic safe fallback & snapshot rollback on failure
bool theme_apply_package(const char *filepath);

#endif // LIXOS_THEME_H
