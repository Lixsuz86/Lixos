#include "theme.h"
#include "vfs.h"
#include "heap.h"
#include "string.h"
#include "font.h"
#include "kprint.h"
#include "wm.h"
#include "mouse.h"

namespace {
    constexpr uint32_t MAX_WALLPAPER_TILE_DIM = 64;
    uint32_t g_wallpaper_tile[MAX_WALLPAPER_TILE_DIM * MAX_WALLPAPER_TILE_DIM];
    uint32_t g_wallpaper_tile_w = 0;
    uint32_t g_wallpaper_tile_h = 0;

    uint32_t compute_checksum(const uint8_t *data, size_t size) {
        uint32_t sum = 0x55AA55AA;
        for (size_t i = 0; i < size; ++i) {
            sum = (sum << 3) | (sum >> 29);
            sum += data[i];
        }
        return sum;
    }

    bool is_safe_string(const char *str, size_t max_len) {
        if (!str) return false;
        size_t len = 0;
        while (len < max_len && str[len] != '\0') {
            unsigned char c = static_cast<unsigned char>(str[len]);
            // Only printable ASCII characters (32 to 126) allowed
            if (c < 32 || c > 126) {
                return false;
            }
            len++;
        }
        return (len < max_len); // Must be null-terminated within max_len
    }
}

bool theme_set_wallpaper_tile(const uint32_t *pixels, uint32_t w, uint32_t h) {
    if (!pixels || w == 0 || h == 0 || w > MAX_WALLPAPER_TILE_DIM || h > MAX_WALLPAPER_TILE_DIM) {
        return false;
    }
    memcpy(g_wallpaper_tile, pixels, static_cast<size_t>(w) * h * sizeof(uint32_t));
    g_wallpaper_tile_w = w;
    g_wallpaper_tile_h = h;
    return true;
}

void theme_clear_wallpaper_tile(void) {
    g_wallpaper_tile_w = 0;
    g_wallpaper_tile_h = 0;
}

const uint32_t* theme_get_wallpaper_tile(uint32_t &out_w, uint32_t &out_h) {
    if (g_wallpaper_tile_w == 0 || g_wallpaper_tile_h == 0) {
        out_w = 0;
        out_h = 0;
        return nullptr;
    }
    out_w = g_wallpaper_tile_w;
    out_h = g_wallpaper_tile_h;
    return g_wallpaper_tile;
}

bool theme_validate_security(const uint8_t *data, size_t size, const char **out_reason) {
    if (!data || size < sizeof(LixThemeHeader)) {
        if (out_reason) *out_reason = "Package data too small or null";
        return false;
    }

    if (size > LIXTHEME_MAX_PKG_SIZE) {
        if (out_reason) *out_reason = "Package size exceeds maximum limit (128 KB)";
        return false;
    }

    const auto *header = reinterpret_cast<const LixThemeHeader *>(data);

    // 1. Magic & Version check (v1: LIXTHM01, v2: LIXTHM02)
    bool is_v1 = (memcmp(header->magic, LIXTHEME_MAGIC, 8) == 0 && header->version == LIXTHEME_VERSION);
    bool is_v2 = (memcmp(header->magic, LIXTHEME_MAGIC_V2, 8) == 0 && header->version == LIXTHEME_VERSION_V2);
    if (!is_v1 && !is_v2) {
        if (out_reason) *out_reason = "Invalid magic/version (must be LIXTHM01 v1 or LIXTHM02 v2)";
        return false;
    }

    size_t hdr_size = is_v2 ? sizeof(LixThemeHeaderV2) : sizeof(LixThemeHeader);
    if (size < hdr_size) {
        if (out_reason) *out_reason = "Package truncated inside extended v2 header";
        return false;
    }

    if (is_v2) {
        const auto *hdr2 = reinterpret_cast<const LixThemeHeaderV2 *>(data);
        if (hdr2->wallpaper_style > 4 || hdr2->corner_radius > 24 || hdr2->panel_opacity < 64) {
            if (out_reason) *out_reason = "Invalid v2 visual parameters out of safe bounds";
            return false;
        }
    }

    // 3. Size check
    if (header->total_size != size) {
        if (out_reason) *out_reason = "Package size mismatch with header total_size";
        return false;
    }

    // 4. Layout check
    if (header->layout > 1) {
        if (out_reason) *out_reason = "Invalid desktop layout identifier";
        return false;
    }

    // 5. String sanitization (Passive text data only)
    if (!is_safe_string(header->name, sizeof(header->name))) {
        if (out_reason) *out_reason = "Theme name contains illegal non-printable characters or is not null-terminated";
        return false;
    }

    if (!is_safe_string(header->author, sizeof(header->author))) {
        if (out_reason) *out_reason = "Theme author contains illegal non-printable characters or is not null-terminated";
        return false;
    }

    // 6. Asset table validation
    if (header->asset_count > LIXTHEME_MAX_ASSETS) {
        if (out_reason) *out_reason = "Asset count exceeds maximum limit (8)";
        return false;
    }

    size_t min_header_size = hdr_size + (header->asset_count * sizeof(LixThemeAssetEntry));
    if (size < min_header_size) {
        if (out_reason) *out_reason = "Package truncated before asset headers";
        return false;
    }

    const auto *assets = reinterpret_cast<const LixThemeAssetEntry *>(data + hdr_size);
    for (uint32_t i = 0; i < header->asset_count; ++i) {
        if (!is_safe_string(assets[i].name, sizeof(assets[i].name))) {
            if (out_reason) *out_reason = "Asset name contains illegal non-printable characters";
            return false;
        }

        if (assets[i].offset < min_header_size || (assets[i].offset + assets[i].size) > size) {
            if (out_reason) *out_reason = "Asset offset or size extends outside package boundary";
            return false;
        }

        uint32_t type_val = assets[i].type;
        if (type_val < 1 || type_val > 4) {
            if (out_reason) *out_reason = "Invalid asset type (must be 1:Font, 2:Icon, 3:Cursor, 4:Wallpaper)";
            return false;
        }

        if (type_val == 1 && assets[i].size != 4096) {
            if (out_reason) *out_reason = "Bitmap font asset must be exactly 4096 bytes";
            return false;
        }

        if (type_val >= 2 && type_val <= 4) {
            if (assets[i].size < 8) {
                if (out_reason) *out_reason = "ARGB pixel asset missing dimension header";
                return false;
            }
            const uint32_t *dims = reinterpret_cast<const uint32_t *>(data + assets[i].offset);
            uint32_t aw = dims[0];
            uint32_t ah = dims[1];
            if (aw == 0 || ah == 0 || aw > MAX_WALLPAPER_TILE_DIM || ah > MAX_WALLPAPER_TILE_DIM) {
                if (out_reason) *out_reason = "ARGB pixel asset dimensions out of safe bounds (1..64)";
                return false;
            }
            if (assets[i].size != (8U + aw * ah * 4U)) {
                if (out_reason) *out_reason = "ARGB pixel asset byte size mismatch";
                return false;
            }
        }
    }

    // =========================================================================
    // 7. CRITICAL SECURITY RULE: Scan for Executable / Script Signatures
    // =========================================================================
    // A theme package MUST NEVER contain executable code, scripts, or macros.
    for (size_t i = 0; i < size; ++i) {
        // Check for ELF executable signature: 0x7F 'E' 'L' 'F'
        if (i + 4 <= size && data[i] == 0x7F && data[i + 1] == 'E' && data[i + 2] == 'L' && data[i + 3] == 'F') {
            if (out_reason) *out_reason = "SECURITY ALERT: Executable ELF binary signature detected in package payload!";
            return false;
        }

        // Check for Script interpreter shebang: '#' '!'
        if (i + 2 <= size && data[i] == '#' && data[i + 1] == '!') {
            if (out_reason) *out_reason = "SECURITY ALERT: Script interpreter shebang (#!) detected in package payload!";
            return false;
        }

        // Check for MS-DOS / PE executable header: 'M' 'Z' (outside of raw bitmap data)
        if (i < min_header_size && i + 2 <= size && data[i] == 'M' && data[i + 1] == 'Z') {
            if (out_reason) *out_reason = "SECURITY ALERT: PE executable signature detected in package header!";
            return false;
        }
    }

    // 8. Checksum verification
    // Payload checksum is computed after header (v1 or v2) to end of file
    size_t check_start = hdr_size;
    uint32_t computed = compute_checksum(data + check_start, size - check_start);
    if (computed != header->checksum) {
        if (out_reason) *out_reason = "Package checksum mismatch (data corruption or unauthorized tampering detected)";
        return false;
    }

    return true;
}

int theme_export_package(const char *filepath, const ThemeConfig &theme, const char *author, bool bundle_font) {
    if (!filepath) return -1;

    uint32_t asset_count = bundle_font ? 1 : 0;
    uint32_t font_size = bundle_font ? sizeof(font8x16) : 0;
    uint32_t total_size = sizeof(LixThemeHeader) + (asset_count * sizeof(LixThemeAssetEntry)) + font_size;

    uint8_t *buf = static_cast<uint8_t *>(kmalloc(total_size));
    if (!buf) return -1;

    memset(buf, 0, total_size);

    auto *header = reinterpret_cast<LixThemeHeader *>(buf);
    memcpy(header->magic, LIXTHEME_MAGIC, 8);
    strncpy(header->name, theme.name, sizeof(header->name) - 1);
    strncpy(header->author, author ? author : "LixOS User", sizeof(header->author) - 1);
    header->version = LIXTHEME_VERSION;
    header->layout = static_cast<uint32_t>(theme.layout);
    header->accent_color = theme.accent_color;
    header->desktop_bg = theme.desktop_bg;
    header->window_bg = theme.window_bg;
    header->titlebar_active_bg = theme.titlebar_active_bg;
    header->titlebar_inactive_bg = theme.titlebar_inactive_bg;
    header->titlebar_fg = theme.titlebar_fg;
    header->panel_bg = theme.panel_bg;
    header->border_color = theme.border_color;
    header->asset_count = asset_count;
    header->total_size = total_size;

    if (bundle_font) {
        auto *assets = reinterpret_cast<LixThemeAssetEntry *>(buf + sizeof(LixThemeHeader));
        strncpy(assets[0].name, "font8x16", sizeof(assets[0].name) - 1);
        assets[0].type = static_cast<uint32_t>(LixAssetType::BITMAP_FONT);
        assets[0].offset = sizeof(LixThemeHeader) + sizeof(LixThemeAssetEntry);
        assets[0].size = font_size;

        // Copy font data into package payload
        memcpy(buf + assets[0].offset, font8x16, font_size);
    }

    // Compute checksum over payload
    size_t check_start = sizeof(LixThemeHeader);
    header->checksum = compute_checksum(buf + check_start, total_size - check_start);

    // Write to VFS
    int fd = vfs_open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) {
        kfree(buf);
        return -1;
    }

    int64_t written = vfs_write(fd, buf, total_size);
    vfs_close(fd);
    kfree(buf);

    if (written != static_cast<int64_t>(total_size)) {
        return -2;
    }

    kprintf("[THEME] Exported theme v1 '%s' -> '%s' (%u bytes, Assets: %u)\n",
            theme.name, filepath, static_cast<unsigned int>(total_size), static_cast<unsigned int>(asset_count));
    return 0;
}

int theme_export_package_v2(const char *filepath, const ThemeConfig &theme, const char *author,
                            bool bundle_font, bool bundle_cursor, bool bundle_wallpaper) {
    if (!filepath) return -1;

    uint32_t asset_count = 0;
    uint32_t payload_bytes = 0;

    if (bundle_font) {
        asset_count++;
        payload_bytes += sizeof(font8x16);
    }

    constexpr uint32_t CW = 12, CH = 18;
    constexpr uint32_t CUR_BYTES = 8U + CW * CH * 4U;
    if (bundle_cursor) {
        asset_count++;
        payload_bytes += CUR_BYTES;
    }

    constexpr uint32_t IW = 16, IH = 16;
    constexpr uint32_t ICO_BYTES = 8U + IW * IH * 4U;
    asset_count++;
    payload_bytes += ICO_BYTES;

    constexpr uint32_t WW = 32, WH = 32;
    constexpr uint32_t WP_BYTES = 8U + WW * WH * 4U;
    if (bundle_wallpaper) {
        asset_count++;
        payload_bytes += WP_BYTES;
    }

    uint32_t table_offset = sizeof(LixThemeHeaderV2);
    uint32_t data_offset  = table_offset + (asset_count * sizeof(LixThemeAssetEntry));
    uint32_t total_size   = data_offset + payload_bytes;

    uint8_t *buf = static_cast<uint8_t *>(kmalloc(total_size));
    if (!buf) return -1;
    memset(buf, 0, total_size);

    auto *hdr2 = reinterpret_cast<LixThemeHeaderV2 *>(buf);
    LixThemeHeader &h = hdr2->base;
    memcpy(h.magic, LIXTHEME_MAGIC_V2, 8);
    strncpy(h.name, theme.name, sizeof(h.name) - 1);
    strncpy(h.author, author ? author : "LixOS User", sizeof(h.author) - 1);
    h.version = LIXTHEME_VERSION_V2;
    h.layout = static_cast<uint32_t>(theme.layout);
    h.accent_color = theme.accent_color;
    h.desktop_bg = theme.desktop_bg;
    h.window_bg = theme.window_bg;
    h.titlebar_active_bg = theme.titlebar_active_bg;
    h.titlebar_inactive_bg = theme.titlebar_inactive_bg;
    h.titlebar_fg = theme.titlebar_fg;
    h.panel_bg = theme.panel_bg;
    h.border_color = theme.border_color;
    h.asset_count = asset_count;
    h.total_size = total_size;

    hdr2->wallpaper_style  = static_cast<uint32_t>(theme.wallpaper_style);
    hdr2->wallpaper_color2 = theme.wallpaper_color2;
    hdr2->corner_radius    = theme.corner_radius;
    hdr2->shadow_alpha     = theme.shadow_alpha;
    hdr2->panel_opacity    = theme.panel_opacity;

    auto *assets = reinterpret_cast<LixThemeAssetEntry *>(buf + table_offset);
    uint32_t cur_asset = 0;
    uint32_t cur_off   = data_offset;

    if (bundle_font) {
        strncpy(assets[cur_asset].name, "font8x16", 31);
        assets[cur_asset].type = static_cast<uint32_t>(LixAssetType::BITMAP_FONT);
        assets[cur_asset].offset = cur_off;
        assets[cur_asset].size = sizeof(font8x16);
        memcpy(buf + cur_off, font8x16, sizeof(font8x16));
        cur_off += sizeof(font8x16);
        cur_asset++;
    }

    if (bundle_cursor) {
        static const char *cur_shape[18] = {
            "B...........", "BB..........", "BAB.........", "BAAB........",
            "BAAAB.......", "BAAAAB......", "BAAAAAB.....", "BAAAAAAB....",
            "BAAAAAAAB...", "BAAAAAAAAB..", "BAAAABBBBB..", "BAAB........",
            "BABB........", "BB.B........", "B..B........", "...B........",
            "............", "............"
        };
        strncpy(assets[cur_asset].name, "cursor_themed", 31);
        assets[cur_asset].type = static_cast<uint32_t>(LixAssetType::CURSOR_ARGB);
        assets[cur_asset].offset = cur_off;
        assets[cur_asset].size = CUR_BYTES;
        uint32_t *out = reinterpret_cast<uint32_t *>(buf + cur_off);
        out[0] = CW;
        out[1] = CH;
        uint32_t *px = out + 2;
        for (uint32_t r = 0; r < CH; ++r) {
            for (uint32_t c = 0; c < CW; ++c) {
                char ch = cur_shape[r][c];
                px[r * CW + c] = (ch == 'B') ? 0xFF000000U : ((ch == 'A') ? theme.accent_color : 0x00000000U);
            }
        }
        cur_off += CUR_BYTES;
        cur_asset++;
    }

    // Icon asset (themed badge 16x16)
    {
        strncpy(assets[cur_asset].name, "icon_badge", 31);
        assets[cur_asset].type = static_cast<uint32_t>(LixAssetType::ICON_ARGB);
        assets[cur_asset].offset = cur_off;
        assets[cur_asset].size = ICO_BYTES;
        uint32_t *out = reinterpret_cast<uint32_t *>(buf + cur_off);
        out[0] = IW;
        out[1] = IH;
        uint32_t *px = out + 2;
        for (uint32_t r = 0; r < IH; ++r) {
            for (uint32_t c = 0; c < IW; ++c) {
                bool border = (r == 0 || c == 0 || r == IH - 1 || c == IW - 1);
                px[r * IW + c] = border ? theme.accent_color : theme.panel_bg;
            }
        }
        cur_off += ICO_BYTES;
        cur_asset++;
    }

    if (bundle_wallpaper) {
        strncpy(assets[cur_asset].name, "wallpaper_tile", 31);
        assets[cur_asset].type = static_cast<uint32_t>(LixAssetType::WALLPAPER_ARGB);
        assets[cur_asset].offset = cur_off;
        assets[cur_asset].size = WP_BYTES;
        uint32_t *out = reinterpret_cast<uint32_t *>(buf + cur_off);
        out[0] = WW;
        out[1] = WH;
        uint32_t *px = out + 2;
        for (uint32_t r = 0; r < WH; ++r) {
            for (uint32_t c = 0; c < WW; ++c) {
                bool grid = (r == 0 || c == 0);
                px[r * WW + c] = grid ? color::lerp(theme.desktop_bg, theme.accent_color, 1, 5)
                                      : color::lerp(theme.desktop_bg, theme.wallpaper_color2, r, WH - 1);
            }
        }
        cur_off += WP_BYTES;
        cur_asset++;
    }

    h.checksum = compute_checksum(buf + sizeof(LixThemeHeaderV2), total_size - sizeof(LixThemeHeaderV2));

    int fd = vfs_open(filepath, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd < 0) {
        kfree(buf);
        return -1;
    }
    int64_t written = vfs_write(fd, buf, total_size);
    vfs_close(fd);
    kfree(buf);
    if (written != static_cast<int64_t>(total_size)) {
        return -2;
    }

    kprintf("[THEME] Exported theme v2 '%s' -> '%s' (%u bytes, Assets: %u)\n",
            theme.name, filepath, static_cast<unsigned int>(total_size), static_cast<unsigned int>(asset_count));
    return 0;
}

int theme_import_package(const char *filepath, ThemeConfig *out_theme) {
    if (!filepath) return -1;

    int fd = vfs_open(filepath, O_RDONLY);
    if (fd < 0) {
        kprintf("[THEME] Failed to open theme package '%s'\n", filepath);
        if (out_theme) *out_theme = themes::WINDOWS_10_DARK;
        return -1;
    }

    uint8_t *buf = static_cast<uint8_t *>(kmalloc(LIXTHEME_MAX_PKG_SIZE));
    if (!buf) {
        vfs_close(fd);
        if (out_theme) *out_theme = themes::WINDOWS_10_DARK;
        return -1;
    }

    int64_t bytes_read = vfs_read(fd, buf, LIXTHEME_MAX_PKG_SIZE);
    vfs_close(fd);

    if (bytes_read <= 0) {
        kfree(buf);
        if (out_theme) *out_theme = themes::WINDOWS_10_DARK;
        return -1;
    }

    const char *reason = nullptr;
    bool valid = theme_validate_security(buf, static_cast<size_t>(bytes_read), &reason);
    if (!valid) {
        kprintf("[SECURITY ALERT] Malicious or invalid theme package in '%s'!\n", filepath);
        kprintf("                 Violation: %s\n", reason ? reason : "Unknown");
        kprintf("[SECURITY] Enforcing safe fallback -> Reverting to default 'Windows 10 Dark' theme.\n");
        if (out_theme) {
            *out_theme = themes::WINDOWS_10_DARK;
        }
        kfree(buf);
        return -2; // Security violation
    }

    const auto *header = reinterpret_cast<const LixThemeHeader *>(buf);
    bool is_v2 = (header->version == LIXTHEME_VERSION_V2);
    kprintf("[THEME] Package v%u '%s' successfully imported:\n", header->version, filepath);
    kprintf("        Name: '%s' | Author: '%s' | Layout: %s\n",
            header->name, header->author,
            (header->layout == 0) ? "Windows 10 Classic" : "macOS GNOME Dock");
    kprintf("        Accent: 0x%08X | Assets Bundled: %u (Self-Contained Dependency Verified)\n",
            header->accent_color, header->asset_count);

    if (out_theme) {
        strncpy(out_theme->name, header->name, sizeof(out_theme->name) - 1);
        out_theme->name[sizeof(out_theme->name) - 1] = '\0';
        out_theme->accent_color = header->accent_color;
        out_theme->desktop_bg = header->desktop_bg;
        out_theme->window_bg = header->window_bg;
        out_theme->titlebar_active_bg = header->titlebar_active_bg;
        out_theme->titlebar_inactive_bg = header->titlebar_inactive_bg;
        out_theme->titlebar_fg = header->titlebar_fg;
        out_theme->panel_bg = header->panel_bg;
        out_theme->border_color = header->border_color;
        out_theme->layout = static_cast<DesktopLayout>(header->layout);

        if (is_v2) {
            const auto *hdr2 = reinterpret_cast<const LixThemeHeaderV2 *>(buf);
            out_theme->wallpaper_style  = static_cast<WallpaperStyle>(hdr2->wallpaper_style);
            out_theme->wallpaper_color2 = hdr2->wallpaper_color2;
            out_theme->corner_radius    = hdr2->corner_radius;
            out_theme->shadow_alpha     = hdr2->shadow_alpha;
            out_theme->panel_opacity    = hdr2->panel_opacity;

            const auto *assets = reinterpret_cast<const LixThemeAssetEntry *>(buf + sizeof(LixThemeHeaderV2));
            for (uint32_t i = 0; i < header->asset_count; ++i) {
                if (assets[i].type == static_cast<uint32_t>(LixAssetType::CURSOR_ARGB)) {
                    const uint32_t *dims = reinterpret_cast<const uint32_t *>(buf + assets[i].offset);
                    mouse_set_custom_cursor(dims + 2, dims[0], dims[1]);
                } else if (assets[i].type == static_cast<uint32_t>(LixAssetType::WALLPAPER_ARGB)) {
                    const uint32_t *dims = reinterpret_cast<const uint32_t *>(buf + assets[i].offset);
                    theme_set_wallpaper_tile(dims + 2, dims[0], dims[1]);
                }
            }
        } else {
            out_theme->wallpaper_style  = WallpaperStyle::SOLID;
            out_theme->wallpaper_color2 = header->desktop_bg;
            out_theme->corner_radius    = 4;
            out_theme->shadow_alpha     = 95;
            out_theme->panel_opacity    = 245;
        }
    }

    kfree(buf);
    return 0;
}

bool theme_apply_package(const char *filepath) {
    ThemeConfig cfg{};
    int res = theme_import_package(filepath, &cfg);
    if (res == 0) {
        wm_apply_theme_with_snapshot(cfg);
        wm_render();
        kprintf("[THEME] Theme '%s' applied to Window Manager successfully.\n", cfg.name);
        return true;
    }

    // On any error or security violation, ensure safe fallback is active
    mouse_reset_cursor();
    theme_clear_wallpaper_tile();
    wm_reset_default_theme();
    wm_render();
    kprintf("[THEME] Safe fallback theme 'Windows 10 Dark' restored.\n");
    return false;
}
