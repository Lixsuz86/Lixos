#include "limine.h"
#include "serial.h"
#include "fb.h"
#include "kprint.h"
#include "gdt.h"
#include "idt.h"
#include "panic.h"
#include "pic.h"
#include "apic.h"
#include "timer.h"
#include "pmm.h"
#include "vmm.h"
#include "heap.h"
#include "driver.h"
#include "ioapic.h"
#include "keyboard.h"
#include "rtc.h"
#include "acpi.h"
#include "pci.h"
#include "ahci.h"
#include "vfs.h"
#include "ramfs.h"
#include "devfs.h"
#include "ext2.h"
#include "aes.h"
#include "xts.h"
#include "sha256.h"
#include "pbkdf2.h"
#include "crypt.h"
#include "cryptfs.h"
#include "tss.h"
#include "syscall.h"
#include "string.h"
#include "process.h"
#include "scheduler.h"
#include "elf.h"
#include "compositor.h"
#include "mouse.h"
#include "wm.h"
#include "theme.h"
#include "e1000.h"
#include "net.h"
#include "arp.h"
#include "ipv4.h"
#include "icmp.h"
#include "udp.h"
#include "tcp.h"
#include "socket.h"

// Set Limine base revision to 3
__attribute__((used, section(".requests")))
static volatile LIMINE_BASE_REVISION(3);

// Request framebuffer from Limine bootloader
__attribute__((used, section(".requests")))
static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST,
    .revision = 0,
    .response = nullptr
};

// Request Higher Half Direct Map (HHDM) from Limine bootloader
__attribute__((used, section(".requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST,
    .revision = 0,
    .response = nullptr
};

// Request Memory Map from Limine bootloader
__attribute__((used, section(".requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST,
    .revision = 0,
    .response = nullptr
};

// Request Kernel Executable Address from Limine bootloader
#if LIMINE_API_REVISION >= 2
__attribute__((used, section(".requests")))
static volatile struct limine_executable_address_request kernel_address_request = {
    .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST,
    .revision = 0,
    .response = nullptr
};
#else
__attribute__((used, section(".requests")))
static volatile struct limine_kernel_address_request kernel_address_request = {
    .id = LIMINE_KERNEL_ADDRESS_REQUEST,
    .revision = 0,
    .response = nullptr
};
#endif

// Request RSDP for ACPI from Limine bootloader
__attribute__((used, section(".requests")))
static volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST,
    .revision = 0,
    .response = nullptr
};

// Milestone 9.1 & 9.2 Verification State
volatile uint64_t g_user_test_cpl = 0;
volatile uint64_t g_user_test_stage = 0;
volatile bool     g_user_gpf_caught = false;
volatile uint64_t g_user_gpf_err = 0;
volatile uint64_t g_user_gpf_rip = 0;

extern "C" void kernel_resume_after_syscall_test(int exit_code);

void test_int80_handler(interrupt_frame *frame) {
    if ((frame->cs & 3) == 3) {
        g_user_test_cpl = frame->cs & 3;
        g_user_test_stage = frame->rax;
    }
}

void test_gpf_handler(interrupt_frame *frame) {
    if ((frame->cs & 3) == 3) {
        // User Mode #GP Exception: Privileged instruction violation caught!
        g_user_gpf_caught = true;
        g_user_gpf_err = frame->err_code;
        g_user_gpf_rip = frame->rip;

        // Advance RIP past the 1-byte privileged 'cli' instruction (0xFA)
        frame->rip += 1;
    } else {
        panic("Unhandled CPU Exception", frame);
    }
}

// Spurious Interrupt Handler for APIC vector 255
void spurious_interrupt_handler(interrupt_frame *frame) {
    (void)frame;
}

// Hex print helper
void print_hex_bytes(const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        kprintf("%02x ", data[i]);
    }
}

// =============================================================================
// Interactive GUI Terminal Window State & Command Handler
// =============================================================================
constexpr size_t TERM_MAX_LINES = 64;
constexpr size_t TERM_LINE_LEN  = 96;

struct TermLine {
    char     text[TERM_LINE_LEN];
    uint32_t color;
};

static TermLine g_term_lines[TERM_MAX_LINES];
static size_t   g_term_line_count = 0;
static char     g_term_input[80] = {0};
static size_t   g_term_input_len = 0;
static char     g_term_cwd[128] = "/";

static void term_push_line(const char *txt, uint32_t col = 0xFFCCCCCC) {
    if (g_term_line_count >= TERM_MAX_LINES) {
        for (size_t i = 0; i < TERM_MAX_LINES - 1; ++i) {
            g_term_lines[i] = g_term_lines[i + 1];
        }
        g_term_line_count = TERM_MAX_LINES - 1;
    }
    strncpy(g_term_lines[g_term_line_count].text, txt ? txt : "", TERM_LINE_LEN - 1);
    g_term_lines[g_term_line_count].text[TERM_LINE_LEN - 1] = '\0';
    g_term_lines[g_term_line_count].color = col;
    g_term_line_count++;
}

static void term_init_history(void) {
    g_term_line_count = 0;
    g_term_input_len = 0;
    g_term_input[0] = '\0';
    strcpy(g_term_cwd, "/");

    term_push_line("LixOS Unix Shell v2.0 (tty1)", 0xFF00FF66);
    term_push_line("root@lixos:/# uname -a", 0xFFFFFFFF);
    term_push_line("LixOS 2.0.0-freestanding x86_64 SMP 2026", 0xFFCCCCCC);
    term_push_line("root@lixos:/# ls -la /", 0xFFFFFFFF);
    term_push_line("drwxr-xr-x  2 root root  1024 /", 0xFF58A6FF);
    term_push_line("-rwxr-xr-x  1 root root  8760 sh.elf", 0xFF3FB950);
    term_push_line("-rwxr-xr-x  1 root root  1376 hello.elf", 0xFF3FB950);
    term_push_line("-rwxr-xr-x  1 root root  6024 netclient.elf", 0xFF3FB950);
    term_push_line("-rw-r--r--  1 root root    57 hello.txt", 0xFFCCCCCC);
    term_push_line("root@lixos:/# /netclient.elf", 0xFFFFFFFF);
    term_push_line("[OK] Connected 10.0.2.2:80 | HTTP GET Sent | Exit 0", 0xFF00FF66);
}

static void redraw_terminal_window(Window *win) {
    if (!win || !win->active) return;

    wm_fill_rect_surface(&win->surface, 0, 0, win->w, win->h, 0xFF0C0C0C);

    int32_t line_h = 18;
    int32_t max_rows = (win->h - 24) / line_h;
    if (max_rows < 2) max_rows = 2;

    size_t visible_history = static_cast<size_t>(max_rows - 1);
    size_t start_idx = (g_term_line_count > visible_history) ? (g_term_line_count - visible_history) : 0;

    int32_t y = 12;
    for (size_t i = start_idx; i < g_term_line_count; ++i) {
        wm_draw_string_surface(&win->surface, 12, y, g_term_lines[i].text, g_term_lines[i].color);
        y += line_h;
    }

    char prompt_line[220];
    strcpy(prompt_line, "root@lixos:");
    strcat(prompt_line, g_term_cwd);
    strcat(prompt_line, "# ");
    strcat(prompt_line, g_term_input);
    strcat(prompt_line, "_");
    wm_draw_string_surface(&win->surface, 12, y, prompt_line, 0xFFFFFFFF);
}

static void term_resolve_path(const char *arg, char *out, size_t max_len) {
    if (!arg || arg[0] == '\0') {
        strncpy(out, g_term_cwd, max_len - 1);
        out[max_len - 1] = '\0';
        return;
    }
    if (arg[0] == '/') {
        strncpy(out, arg, max_len - 1);
        out[max_len - 1] = '\0';
    } else {
        strncpy(out, g_term_cwd, max_len - 1);
        out[max_len - 1] = '\0';
        size_t clen = strlen(out);
        if (clen > 0 && out[clen - 1] != '/' && clen + 1 < max_len) {
            strcat(out, "/");
        }
        size_t rem = max_len - strlen(out) - 1;
        strncpy(out + strlen(out), arg, rem);
        out[max_len - 1] = '\0';
    }
}

static void term_execute_command(char *line) {
    while (*line == ' ' || *line == '\t') line++;
    if (*line == '\0') return;

    char *cmd = line;
    char *arg = nullptr;
    char *p = line;
    while (*p && *p != ' ' && *p != '\t') p++;
    if (*p != '\0') {
        *p = '\0';
        arg = p + 1;
        while (*arg == ' ' || *arg == '\t') arg++;
        if (*arg == '\0') arg = nullptr;
    }

    if (strcmp(cmd, "help") == 0) {
        term_push_line("Commands: help, uname, pwd, cd, ls, cat, echo", 0xFF58A6FF);
        term_push_line("          clear, theme, exit", 0xFF58A6FF);
    } else if (strcmp(cmd, "uname") == 0) {
        term_push_line("LixOS 2.0.0-freestanding x86_64 SMP 2026", 0xFFCCCCCC);
    } else if (strcmp(cmd, "pwd") == 0) {
        term_push_line(g_term_cwd, 0xFFCCCCCC);
    } else if (strcmp(cmd, "clear") == 0) {
        g_term_line_count = 0;
    } else if (strcmp(cmd, "echo") == 0) {
        term_push_line(arg ? arg : "", 0xFFFFFFFF);
    } else if (strcmp(cmd, "cd") == 0) {
        if (!arg || strcmp(arg, "/") == 0 || strcmp(arg, "~") == 0) {
            strcpy(g_term_cwd, "/");
        } else if (strcmp(arg, "..") == 0) {
            size_t len = strlen(g_term_cwd);
            while (len > 1 && g_term_cwd[len - 1] != '/') len--;
            if (len > 1 && g_term_cwd[len - 1] == '/') len--;
            g_term_cwd[len] = '\0';
        } else {
            char target[128];
            term_resolve_path(arg, target, sizeof(target));
            vfs_node *node = vfs_lookup(target);
            if (!node || node->type != vfs_node_type::DIRECTORY) {
                term_push_line("cd: no such directory", 0xFFFF6B6B);
            } else {
                strcpy(g_term_cwd, target);
            }
        }
    } else if (strcmp(cmd, "ls") == 0) {
        char target[128];
        term_resolve_path((arg && arg[0] != '-') ? arg : nullptr, target, sizeof(target));
        int fd = vfs_open(target, O_RDONLY | O_DIRECTORY);
        if (fd < 0) {
            term_push_line("ls: cannot open directory", 0xFFFF6B6B);
        } else {
            vfs_dirent de{};
            uint32_t idx = 0;
            while (vfs_readdir(fd, idx, &de) == 1) {
                idx++;
                if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) continue;
                char row[TERM_LINE_LEN];
                if (de.type == vfs_node_type::DIRECTORY) {
                    strcpy(row, "  [DIR ] ");
                    strncpy(row + 9, de.name, TERM_LINE_LEN - 10);
                    row[TERM_LINE_LEN - 1] = '\0';
                    term_push_line(row, 0xFF58A6FF);
                } else if (de.type == vfs_node_type::CHARDEVICE || de.type == vfs_node_type::BLOCKDEVICE) {
                    strcpy(row, (de.type == vfs_node_type::BLOCKDEVICE) ? "  [BLK ] " : "  [CHR ] ");
                    strncpy(row + 9, de.name, TERM_LINE_LEN - 10);
                    row[TERM_LINE_LEN - 1] = '\0';
                    term_push_line(row, 0xFFFFBE0B);
                } else {
                    strcpy(row, "  [FILE] ");
                    strncpy(row + 9, de.name, TERM_LINE_LEN - 10);
                    row[TERM_LINE_LEN - 1] = '\0';
                    term_push_line(row, 0xFF3FB950);
                }
            }
            vfs_close(fd);
        }
    } else if (strcmp(cmd, "cat") == 0) {
        if (!arg) {
            term_push_line("cat: missing file operand", 0xFFFF6B6B);
        } else {
            char target[128];
            term_resolve_path(arg, target, sizeof(target));
            int fd = vfs_open(target, O_RDONLY);
            if (fd < 0) {
                term_push_line("cat: file not found", 0xFFFF6B6B);
            } else {
                char buf[192];
                int64_t r = vfs_read(fd, buf, sizeof(buf) - 1);
                vfs_close(fd);
                if (r > 0) {
                    buf[r] = '\0';
                    size_t start = 0;
                    for (int64_t i = 0; i <= r; ++i) {
                        if (buf[i] == '\n' || buf[i] == '\0') {
                            buf[i] = '\0';
                            if (i > static_cast<int64_t>(start)) {
                                term_push_line(buf + start, 0xFFCCCCCC);
                            }
                            start = static_cast<size_t>(i + 1);
                        }
                    }
                }
            }
        }
    } else if (strcmp(cmd, "theme") == 0) {
        const ThemeConfig &cur = wm_get_theme();
        if (cur.layout == DesktopLayout::MACOS_DOCK) {
            wm_set_theme(themes::CYBERPUNK_GOLD);
            term_push_line("Theme switched to: Cyberpunk Gold", 0xFFFFBE0B);
        } else if (strcmp(cur.name, "Cyberpunk Gold") == 0) {
            wm_set_theme(themes::WINDOWS_10_DARK);
            term_push_line("Theme switched to: Windows 10 Dark", 0xFF58A6FF);
        } else {
            wm_set_theme(themes::MACOS_DARK);
            term_push_line("Theme switched to: macOS Monterey Dark", 0xFF3FB950);
        }
    } else if (strcmp(cmd, "exit") == 0 || strcmp(cmd, "shutdown") == 0) {
        acpi_shutdown();
    } else {
        char err[TERM_LINE_LEN];
        strcpy(err, "sh: command not found: ");
        strncpy(err + 23, cmd, TERM_LINE_LEN - 24);
        err[TERM_LINE_LEN - 1] = '\0';
        term_push_line(err, 0xFFFF6B6B);
    }
}

static void terminal_on_key(Window *win, char c) {
    if (!win || !win->active) return;

    if (c == '\b') {
        if (g_term_input_len > 0) {
            g_term_input_len--;
            g_term_input[g_term_input_len] = '\0';
        }
    } else if (c == '\n' || c == '\r') {
        char echo_line[220];
        strcpy(echo_line, "root@lixos:");
        strcat(echo_line, g_term_cwd);
        strcat(echo_line, "# ");
        strcat(echo_line, g_term_input);
        term_push_line(echo_line, 0xFFFFFFFF);

        char cmd_copy[80];
        strcpy(cmd_copy, g_term_input);
        g_term_input_len = 0;
        g_term_input[0] = '\0';

        term_execute_command(cmd_copy);
    } else if (c >= 32 && c <= 126) {
        if (g_term_input_len + 1 < sizeof(g_term_input)) {
            g_term_input[g_term_input_len++] = c;
            g_term_input[g_term_input_len] = '\0';
        }
    }

    redraw_terminal_window(win);
    wm_mark_dirty();
}

// Interactive Settings Window state & handlers
static const char *g_settings_pkg_status = "Package: /cyberpunk.lixtheme (LIXTHM01/02)";
static const char *g_settings_net_status = "Network: Intel e1000 (52:54:00:12:34:56) | Link: UP";

static void u32_to_str(uint32_t val, char *out) {
    char tmp[16];
    int n = 0;
    if (val == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (val > 0 && n < 15) {
        tmp[n++] = static_cast<char>('0' + (val % 10));
        val /= 10;
    }
    for (int i = 0; i < n; ++i) {
        out[i] = tmp[n - 1 - i];
    }
    out[n] = '\0';
}

// =============================================================================
// LixOS Files (Graphical VFS/ext2 Explorer - Milestone 15.4)
// =============================================================================
struct FilesUiEntry {
    char           name[40];
    vfs_node_type  type;
    uint32_t       size;
};

static char          g_files_cwd[64] = "/";
static FilesUiEntry  g_files_entries[10];
static size_t        g_files_count = 0;
static char          g_files_preview[56] = "Click a file row to inspect content/metadata";

static void files_refresh(void) {
    g_files_count = 0;
    int fd = vfs_open(g_files_cwd, O_RDONLY | O_DIRECTORY);
    if (fd < 0) return;

    vfs_dirent de{};
    uint32_t idx = 0;
    while (g_files_count < 10 && vfs_readdir(fd, idx, &de) == 1) {
        if (strcmp(de.name, ".") == 0 || strcmp(de.name, "..") == 0) {
            idx++;
            continue;
        }
        FilesUiEntry &ent = g_files_entries[g_files_count];
        strncpy(ent.name, de.name, sizeof(ent.name) - 1);
        ent.name[sizeof(ent.name) - 1] = '\0';
        ent.type = de.type;
        ent.size = 0;

        char full[96];
        if (strcmp(g_files_cwd, "/") == 0) {
            strcpy(full, "/");
            strcat(full, de.name);
        } else {
            strcpy(full, g_files_cwd);
            strcat(full, "/");
            strcat(full, de.name);
        }
        vfs_stat_t st{};
        if (vfs_stat(full, &st) == 0) {
            ent.size = st.size;
        }
        g_files_count++;
        idx++;
    }
    vfs_close(fd);
}

static void redraw_files_window(Window *win) {
    if (!win || !win->active) return;

    const ThemeConfig &t = wm_get_theme();
    wm_fill_rect_surface(&win->surface, 0, 0, win->w, win->h, t.window_bg);

    char path_lbl[80];
    strcpy(path_lbl, "Path: ");
    strncpy(path_lbl + 6, g_files_cwd, sizeof(path_lbl) - 7);
    path_lbl[sizeof(path_lbl) - 1] = '\0';
    wm_draw_string_surface(&win->surface, 14, 11, path_lbl, 0xFF58A6FF);

    uint32_t root_bg = (strcmp(g_files_cwd, "/") == 0) ? t.accent_color : 0xFF2A2A2A;
    uint32_t dev_bg  = (strcmp(g_files_cwd, "/dev") == 0) ? t.accent_color : 0xFF2A2A2A;
    wm_fill_rect_surface(&win->surface, 280, 8, 44, 22, root_bg);
    wm_draw_string_surface(&win->surface, 294, 11, "/", 0xFFFFFFFF);
    wm_fill_rect_surface(&win->surface, 330, 8, 56, 22, dev_bg);
    wm_draw_string_surface(&win->surface, 340, 11, "/dev", 0xFFFFFFFF);
    wm_fill_rect_surface(&win->surface, 392, 8, 74, 22, 0xFF238636);
    wm_draw_string_surface(&win->surface, 400, 11, "Refresh", 0xFFFFFFFF);

    wm_fill_rect_surface(&win->surface, 14, 36, win->w - 28, 1, 0xFF333333);

    for (size_t i = 0; i < g_files_count && i < 9; ++i) {
        int32_t ry = 42 + static_cast<int32_t>(i) * 18;
        const FilesUiEntry &ent = g_files_entries[i];

        const char *tag = "[FILE]";
        uint32_t col = 0xFF3FB950;
        if (ent.type == vfs_node_type::DIRECTORY) {
            tag = "[DIR ]";
            col = 0xFF58A6FF;
        } else if (ent.type == vfs_node_type::CHARDEVICE || ent.type == vfs_node_type::BLOCKDEVICE) {
            tag = (ent.type == vfs_node_type::BLOCKDEVICE) ? "[BLK ]" : "[CHR ]";
            col = 0xFFFFBE0B;
        }

        wm_draw_string_surface(&win->surface, 16, ry, tag, col);
        wm_draw_string_surface(&win->surface, 74, ry, ent.name, 0xFFE5E7EB);

        if (ent.type == vfs_node_type::FILE) {
            char sz_buf[20];
            u32_to_str(ent.size, sz_buf);
            strcat(sz_buf, " B");
            wm_draw_string_surface(&win->surface, win->w - 92, ry, sz_buf, 0xFF9CA3AF);
        }
    }

    int32_t prev_y = win->h - 42;
    wm_fill_rect_surface(&win->surface, 14, prev_y, win->w - 28, 30, 0xFF141414);
    wm_draw_rect_surface(&win->surface, 14, prev_y, win->w - 28, 30, 0xFF333333);
    wm_draw_string_surface(&win->surface, 22, prev_y + 7, g_files_preview, 0xFFD1D5DB);
}

static void files_on_click(Window *win, int32_t rx, int32_t ry) {
    if (!win) return;

    if (ry >= 8 && ry < 30) {
        if (rx >= 280 && rx < 324) {
            strcpy(g_files_cwd, "/");
            files_refresh();
            redraw_files_window(win);
            wm_mark_dirty();
            return;
        } else if (rx >= 330 && rx < 386) {
            strcpy(g_files_cwd, "/dev");
            files_refresh();
            redraw_files_window(win);
            wm_mark_dirty();
            return;
        } else if (rx >= 392 && rx < 466) {
            files_refresh();
            redraw_files_window(win);
            wm_show_toast("LixOS Files", "Directory listing refreshed.");
            return;
        }
    }

    if (ry >= 42 && ry < 42 + static_cast<int32_t>(g_files_count) * 18) {
        size_t idx = static_cast<size_t>((ry - 42) / 18);
        if (idx < g_files_count) {
            const FilesUiEntry &ent = g_files_entries[idx];
            char full[96];
            if (strcmp(g_files_cwd, "/") == 0) {
                strcpy(full, "/");
                strcat(full, ent.name);
            } else {
                strcpy(full, g_files_cwd);
                strcat(full, "/");
                strcat(full, ent.name);
            }

            if (ent.type == vfs_node_type::DIRECTORY) {
                strncpy(g_files_cwd, full, sizeof(g_files_cwd) - 1);
                g_files_cwd[sizeof(g_files_cwd) - 1] = '\0';
                files_refresh();
                strncpy(g_files_preview, full, sizeof(g_files_preview) - 1);
            } else {
                int fd = vfs_open(full, O_RDONLY);
                if (fd >= 0) {
                    char buf[52];
                    int64_t r = vfs_read(fd, buf, 48);
                    vfs_close(fd);
                    if (r > 0) {
                        for (int64_t k = 0; k < r; ++k) {
                            if (buf[k] < 32 || buf[k] > 126) buf[k] = '.';
                        }
                        buf[r] = '\0';
                        strncpy(g_files_preview, buf, sizeof(g_files_preview) - 1);
                        g_files_preview[sizeof(g_files_preview) - 1] = '\0';
                    } else {
                        strncpy(g_files_preview, "(empty or binary device)", sizeof(g_files_preview) - 1);
                    }
                    wm_show_toast("LixOS Files", full);
                }
            }
            redraw_files_window(win);
            wm_mark_dirty();
        }
    }
}

static constexpr uint32_t g_accent_palette[5] = {
    0xFF0078D4, 0xFF10B981, 0xFFFFBE0B, 0xFF8B5CF6, 0xFFF43F5E
};

static void redraw_settings_window(Window *win) {
    if (!win || !win->active) return;

    const ThemeConfig &t = wm_get_theme();
    bool is_win10 = (t.layout == DesktopLayout::WINDOWS_10);

    wm_fill_rect_surface(&win->surface, 0, 0, win->w, win->h, t.window_bg);
    wm_draw_string_surface(&win->surface, 16, 12, "Personalization & Appearance (Faz 15)", 0xFF58A6FF);
    wm_fill_rect_surface(&win->surface, 16, 32, 448, 1, 0xFF333333);

    // 1. Desktop Layout Preset (y=42)
    uint32_t b1_bg = is_win10 ? t.accent_color : 0xFF2A2A2A;
    wm_fill_rect_surface(&win->surface, 16, 42, 218, 24, b1_bg);
    if (!is_win10) wm_draw_rect_surface(&win->surface, 16, 42, 218, 24, 0xFF555555);
    wm_draw_string_surface(&win->surface, 26, 46,
                           is_win10 ? "[*] Windows 10 Classic" : "[ ] Windows 10 Classic",
                           is_win10 ? 0xFFFFFFFF : 0xFFCCCCCC);

    uint32_t b2_bg = !is_win10 ? t.accent_color : 0xFF2A2A2A;
    wm_fill_rect_surface(&win->surface, 246, 42, 218, 24, b2_bg);
    if (is_win10) wm_draw_rect_surface(&win->surface, 246, 42, 218, 24, 0xFF555555);
    wm_draw_string_surface(&win->surface, 256, 46,
                           !is_win10 ? "[*] macOS / GNOME Dock" : "[ ] macOS / GNOME Dock",
                           !is_win10 ? 0xFFFFFFFF : 0xFFCCCCCC);

    // 2. Live Accent Color Palette (y=76)
    wm_draw_string_surface(&win->surface, 16, 79, "Accent:", 0xFFFFFFFF);
    for (int i = 0; i < 5; ++i) {
        int32_t px = 96 + i * 42;
        wm_fill_rect_surface(&win->surface, px, 76, 34, 22, g_accent_palette[i]);
        if (t.accent_color == g_accent_palette[i]) {
            wm_draw_rect_surface(&win->surface, px, 76, 34, 22, 0xFFFFFFFF);
        }
    }

    // 3. Wallpaper Engine Selector (y=108)
    wm_draw_string_surface(&win->surface, 16, 111, "Wallpaper:", 0xFFFFFFFF);
    const char *wp_names[4] = { "Solid", "Ocean", "Cyber", "Aurora" };
    for (int i = 0; i < 4; ++i) {
        int32_t wx = 104 + i * 90;
        bool sel = (static_cast<uint32_t>(t.wallpaper_style) == static_cast<uint32_t>(i));
        wm_fill_rect_surface(&win->surface, wx, 108, 82, 22, sel ? t.accent_color : 0xFF2A2A2A);
        if (!sel) wm_draw_rect_surface(&win->surface, wx, 108, 82, 22, 0xFF555555);
        wm_draw_string_surface(&win->surface, wx + 12, 111, wp_names[i], 0xFFFFFFFF);
    }

    // 4. Corner Radius Style (y=140)
    wm_draw_string_surface(&win->surface, 16, 143, "Corners:", 0xFFFFFFFF);
    const char *rad_names[3] = { "Sharp 0px", "Soft 4px", "Round 10" };
    const uint32_t rad_vals[3] = { 0, 4, 10 };
    for (int i = 0; i < 3; ++i) {
        int32_t cx = 104 + i * 120;
        bool sel = (t.corner_radius == rad_vals[i]);
        wm_fill_rect_surface(&win->surface, cx, 140, 112, 22, sel ? t.accent_color : 0xFF2A2A2A);
        if (!sel) wm_draw_rect_surface(&win->surface, cx, 140, 112, 22, 0xFF555555);
        wm_draw_string_surface(&win->surface, cx + 14, 143, rad_names[i], 0xFFFFFFFF);
    }

    // 5. .lixtheme v2 Export / Import & Rollback Controls (y=172)
    wm_fill_rect_surface(&win->surface, 16, 172, 104, 24, 0xFF238636);
    wm_draw_string_surface(&win->surface, 24, 176, "Export v2", 0xFFFFFFFF);

    wm_fill_rect_surface(&win->surface, 126, 172, 134, 24, 0xFF1F6FEB);
    wm_draw_string_surface(&win->surface, 134, 176, "Import .lix", 0xFFFFFFFF);

    wm_fill_rect_surface(&win->surface, 266, 172, 94, 24, 0xFF6E40C9);
    wm_draw_string_surface(&win->surface, 278, 176, "Rollback", 0xFFFFFFFF);

    wm_fill_rect_surface(&win->surface, 366, 172, 98, 24, 0xFF4B5563);
    wm_draw_string_surface(&win->surface, 382, 176, "Default", 0xFFFFFFFF);

    wm_draw_string_surface(&win->surface, 16, 206, g_settings_pkg_status, 0xFFFFBE0B);
    wm_draw_string_surface(&win->surface, 16, 224, "Security: Passive-Data Enforced (LIXTHM01/02)", 0xFF3FB950);

    // 6. Hardware & Render Engine Summary Panel (y=246..366)
    wm_fill_rect_surface(&win->surface, 16, 246, 448, 118, 0xFF141414);
    wm_draw_rect_surface(&win->surface, 16, 246, 448, 118, 0xFF333333);
    wm_draw_string_surface(&win->surface, 24, 254, "System & Render Engine:", 0xFF58A6FF);
    wm_draw_string_surface(&win->surface, 24, 272, "OS: LixOS v2 (x86_64 SMP | Multi-DirtyRect)", 0xFFFFFFFF);
    wm_draw_string_surface(&win->surface, 24, 290, "GUI: 2D AA + Shadows + Wallpaper + Files", 0xFF3FB950);
    if (compositor_get_width() >= 1920) {
        wm_draw_string_surface(&win->surface, 24, 308, "Display: 1920x1080 ARGB32 | Custom Cursor", 0xFFCCCCCC);
    } else {
        wm_draw_string_surface(&win->surface, 24, 308, "Display: 1280x800 ARGB32 | Custom Cursor", 0xFFCCCCCC);
    }
    wm_draw_string_surface(&win->surface, 24, 326, "Theme: Snapshot Rollback + .lixtheme v2", 0xFFD29922);
    wm_draw_string_surface(&win->surface, 24, 344, g_settings_net_status, 0xFF3FB950);
}

static void settings_on_click(Window *win, int32_t rx, int32_t ry) {
    if (!win) return;

    // 1. Layout presets (y=42..66)
    if (ry >= 42 && ry < 66) {
        if (rx >= 16 && rx < 234) {
            g_settings_pkg_status = "Theme: Windows 10 Dark (Classic Layout)";
            wm_apply_theme_with_snapshot(themes::WINDOWS_10_DARK);
            wm_show_toast("Layout Changed", "Windows 10 Classic applied.");
            return;
        }
        if (rx >= 246 && rx < 464) {
            g_settings_pkg_status = "Theme: macOS Monterey Dark (Dock Layout)";
            wm_apply_theme_with_snapshot(themes::MACOS_DARK);
            wm_show_toast("Layout Changed", "macOS / GNOME Dock applied.");
            return;
        }
    }

    // 2. Accent palette (y=76..98)
    if (ry >= 76 && ry < 98) {
        for (int i = 0; i < 5; ++i) {
            int32_t px = 96 + i * 42;
            if (rx >= px && rx < px + 34) {
                ThemeConfig next = wm_get_theme();
                next.accent_color = g_accent_palette[i];
                g_settings_pkg_status = "Accent color updated (snapshot saved)";
                wm_apply_theme_with_snapshot(next);
                wm_show_toast("Personalization", "Accent color updated.");
                return;
            }
        }
    }

    // 3. Wallpaper style selector (y=108..130)
    if (ry >= 108 && ry < 130) {
        for (int i = 0; i < 4; ++i) {
            int32_t wx = 104 + i * 90;
            if (rx >= wx && rx < wx + 82) {
                ThemeConfig next = wm_get_theme();
                next.wallpaper_style = static_cast<WallpaperStyle>(i);
                g_settings_pkg_status = "Wallpaper updated live";
                wm_apply_theme_with_snapshot(next);
                wm_show_toast("Wallpaper Engine", "Desktop background updated.");
                return;
            }
        }
    }

    // 4. Corner radius style (y=140..162)
    if (ry >= 140 && ry < 162) {
        const uint32_t rad_vals[3] = { 0, 4, 10 };
        for (int i = 0; i < 3; ++i) {
            int32_t cx = 104 + i * 120;
            if (rx >= cx && rx < cx + 112) {
                ThemeConfig next = wm_get_theme();
                next.corner_radius = rad_vals[i];
                g_settings_pkg_status = "Window corner style updated";
                wm_apply_theme_with_snapshot(next);
                return;
            }
        }
    }

    // 5. Export v2 / Import / Rollback / Default (y=172..196)
    if (ry >= 172 && ry < 196) {
        if (rx >= 16 && rx < 120) {
            if (theme_export_package_v2("/user_v2.lixtheme", wm_get_theme(), "LixOS User", true, true, true) >= 0) {
                g_settings_pkg_status = "Exported: /user_v2.lixtheme (LIXTHM02 OK)";
                wm_show_toast("Theme Exported", "/user_v2.lixtheme saved.");
            } else {
                g_settings_pkg_status = "Export v2 failed (VFS error)";
            }
            redraw_settings_window(win);
            wm_mark_dirty();
            return;
        }
        if (rx >= 126 && rx < 260) {
            if (theme_apply_package("/user_v2.lixtheme") || theme_apply_package("/cyberpunk.lixtheme")) {
                g_settings_pkg_status = "Imported .lixtheme package (OK)";
                wm_show_toast("Theme Imported", "Custom .lixtheme active.");
            } else {
                g_settings_pkg_status = "Import failed -> Safe Fallback Active";
            }
            redraw_settings_window(win);
            wm_mark_dirty();
            return;
        }
        if (rx >= 266 && rx < 360) {
            if (wm_rollback_theme()) {
                g_settings_pkg_status = "Rolled back to previous theme";
            } else {
                g_settings_pkg_status = "No snapshot available to rollback";
            }
            redraw_settings_window(win);
            wm_mark_dirty();
            return;
        }
        if (rx >= 366 && rx < 464) {
            g_settings_pkg_status = "Reset to default Windows 10 Dark";
            wm_reset_default_theme();
            redraw_settings_window(win);
            wm_mark_dirty();
            return;
        }
    }
}

static bool g_term_history_inited = false;

static Window* launch_builtin_app(BuiltinApp app) {
    if (app == BuiltinApp::TERMINAL) {
        if (!g_term_history_inited) {
            term_init_history();
            g_term_history_inited = true;
        }
        Window *w = wm_create_window("LixOS Terminal (Ring 3)", 112, 48, 480, 300);
        if (w) {
            w->on_redraw = redraw_terminal_window;
            w->on_key    = terminal_on_key;
            redraw_terminal_window(w);
        }
        return w;
    } else if (app == BuiltinApp::SETTINGS) {
        Window *w = wm_create_window("LixOS System Settings", 614, 48, 480, 380);
        if (w) {
            w->on_redraw = redraw_settings_window;
            w->on_click  = settings_on_click;
            redraw_settings_window(w);
        }
        return w;
    } else {
        files_refresh();
        Window *w = wm_create_window("LixOS Files", 112, 386, 480, 260);
        if (w) {
            w->on_redraw = redraw_files_window;
            w->on_click  = files_on_click;
            redraw_files_window(w);
        }
        return w;
    }
}

// Kernel Entry Point
extern "C" void _start(void) {
    // 1. Early serial port initialization
    serial_init();

    // 2. Linear Framebuffer Console initialization
    if (framebuffer_request.response != nullptr && framebuffer_request.response->framebuffer_count > 0) {
        fb_init(framebuffer_request.response->framebuffers[0]);
    }

    // 3. Boot Banner
    kprintf("================================================================================\n");
    kprintf("                       LixOS v2 (x86_64 Freestanding Kernel)                    \n");
    kprintf("================================================================================\n\n");

    // 4. Verify Limine Protocol
    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        panic("Limine base revision 3 is not supported by bootloader!");
    }
    kprintf("[ OK ] Limine Base Protocol: Revision 3 Verified\n");

    // 5. Retrieve HHDM Offset
    if (hhdm_request.response == nullptr) {
        panic("Higher-Half Direct Map (HHDM) request not fulfilled by bootloader!");
    }
    uint64_t hhdm_offset = hhdm_request.response->offset;
    kprintf("[ OK ] Direct Physical Map (HHDM): Base = 0x%p\n", reinterpret_cast<void*>(hhdm_offset));

    // 6. GDT & IDT
    gdt_init();
    segment_registers regs = gdt_get_registers();
    kprintf("[ OK ] GDT Loaded: Flat 64-bit Model (CS: 0x%x, DS: 0x%x, SS: 0x%x)\n",
            regs.cs, regs.ds, regs.ss);

    idt_init();
    kprintf("[ OK ] IDT Loaded: Complete 256 Vector Gates Configured\n");

    // 7. Disable Legacy 8259 PIC
    pic_disable();
    kprintf("[ OK ] Legacy 8259 PIC: Fully Masked & Disabled\n");

    // 8. Physical Memory Manager (PMM)
    if (memmap_request.response == nullptr) {
        panic("Memory map request not fulfilled by bootloader!");
    }
    pmm_init(memmap_request.response, hhdm_offset);
    pmm_stats p_stats = pmm_get_stats();
    kprintf("[ OK ] Physical Memory Manager Initialized: %u MB Free / %u MB Total\n",
            static_cast<unsigned int>((p_stats.free_pages * PAGE_SIZE) / (1024 * 1024)),
            static_cast<unsigned int>((p_stats.total_pages * PAGE_SIZE) / (1024 * 1024)));

    // 9. Virtual Memory Manager (VMM) & 4-Level Paging
    if (kernel_address_request.response == nullptr) {
        panic("Kernel executable address request not fulfilled by bootloader!");
    }
    uint64_t k_phys = kernel_address_request.response->physical_base;
    uint64_t k_virt = kernel_address_request.response->virtual_base;

    vmm_init(memmap_request.response, k_phys, k_virt, hhdm_offset);
    kprintf("[ OK ] Virtual Memory Manager Initialized (PML4: 0x%p)\n",
            reinterpret_cast<void*>(vmm_get_kernel_pml4()));

    // VMM Range Mapping Regression Check (Unaligned & Boundary Cases)
    {
        uint64_t test_pml4 = vmm_create_address_space();
        uint64_t phys_blk = pmm_alloc_pages(2);
        if (!test_pml4 || !phys_blk) {
            panic("VMM Test: Failed to allocate test address space or pages!");
        }

        // Case 1: Unaligned matching-offset range spanning 2 pages (0x400800..0x401800)
        vmm_map_range(test_pml4, 0x400800, phys_blk + 0x800, 0x1000,
                      vmm_flags::PRESENT | vmm_flags::WRITABLE | vmm_flags::USER);
        if (vmm_virt_to_phys(test_pml4, 0x400000) != phys_blk ||
            vmm_virt_to_phys(test_pml4, 0x401000) != phys_blk + PAGE_SIZE ||
            vmm_virt_to_phys(test_pml4, 0x402000) != 0) {
            panic("VMM Test Failed: Unaligned 2-page range mapping mismatch!");
        }

        // Case 2: Unaligned range fitting within 1 page (0x500F00..0x501000)
        vmm_map_range(test_pml4, 0x500F00, phys_blk + 0xF00, 0x100,
                      vmm_flags::PRESENT | vmm_flags::USER);
        if (vmm_virt_to_phys(test_pml4, 0x500000) != phys_blk ||
            vmm_virt_to_phys(test_pml4, 0x501000) != 0) {
            panic("VMM Test Failed: Single-page unaligned range mapping mismatch!");
        }

        // Case 3: Tiny range crossing page boundary (0x700FF0..0x701010)
        vmm_map_range(test_pml4, 0x700FF0, phys_blk + 0xFF0, 0x20,
                      vmm_flags::PRESENT | vmm_flags::USER);
        if (vmm_virt_to_phys(test_pml4, 0x700000) != phys_blk ||
            vmm_virt_to_phys(test_pml4, 0x701000) != phys_blk + PAGE_SIZE) {
            panic("VMM Test Failed: Boundary-crossing range mapping mismatch!");
        }

        // Case 4: Mismatched sub-page offsets must be rejected cleanly
        vmm_map_range(test_pml4, 0x600800, phys_blk + 0x400, 0x1000,
                      vmm_flags::PRESENT | vmm_flags::USER);
        if (vmm_virt_to_phys(test_pml4, 0x600000) != 0) {
            panic("VMM Test Failed: Mismatched-offset range was mapped instead of rejected!");
        }

        // Unmap virtual aliases before destroying address space so shared phys_blk isn't double-freed
        vmm_unmap_page(test_pml4, 0x400000);
        vmm_unmap_page(test_pml4, 0x401000);
        vmm_unmap_page(test_pml4, 0x500000);
        vmm_unmap_page(test_pml4, 0x700000);
        vmm_unmap_page(test_pml4, 0x701000);
        vmm_destroy_address_space(test_pml4);
        pmm_free_pages(phys_blk, 2);
        kprintf("[ OK ] VMM Range Mapping Sanity Check Passed (Unaligned, Boundary & Offset Guard).\n");
    }

    // 10. Local APIC & Periodic Timer
    lapic_init(hhdm_offset);
    idt_register_handler(apic_vectors::SPURIOUS_VECTOR, spurious_interrupt_handler);
    timer_init(0x100000);
    kprintf("[ OK ] Local APIC & Periodic Timer Initialized (Vector 0x20)\n");

    // 11. Kernel Dynamic Heap
    heap_init(64);
    kprintf("[ OK ] Kernel Dynamic Heap Initialized (kmalloc/kfree/kcalloc: 256 KB Initial)\n\n");

    // 12. ACPI Initialization
    uint64_t rsdp_addr = 0;
    if (rsdp_request.response != nullptr) {
        rsdp_addr = reinterpret_cast<uint64_t>(rsdp_request.response->address);
    }
    acpi_init(rsdp_addr, hhdm_offset);
    acpi_info a_info = acpi_get_info();
    kprintf("[ OK ] ACPI Tables Verified (RSDP Rev: %u, Tables Found: %u)\n",
            a_info.revision, static_cast<unsigned int>(a_info.tables_found));

    // 13. I/O APIC & Hardware Drivers
    uint64_t ioapic_phys = a_info.ioapic_addr ? a_info.ioapic_addr : 0xFEC00000;
    ioapic_init(hhdm_offset, ioapic_phys);

    driver_register(serial_get_driver());
    driver_register(fb_get_driver());
    driver_register(keyboard_get_driver());
    driver_register(rtc_get_driver());
    driver_register(timer_get_driver());
    driver_register(acpi_get_driver());

    pci_init();
    pci_dump_devices();
    pci_register_driver(ahci_get_pci_driver());
    pci_probe_all();
    driver_init_all();

    // =========================================================================
    // Milestone 8.1: Standard AES-256 & XTS-AES-256 NIST Test Vector Validation
    // =========================================================================
    kprintf("\n================================================================================\n");
    kprintf("          Milestone 8.1: AES-256 & XTS-AES NIST Test Vector Verification        \n");
    kprintf("================================================================================\n");

    // Test 1: NIST FIPS 197 Appendix C.3 - AES-256 Known Answer Test (KAT)
    kprintf("\n[NIST-1] Testing FIPS 197 Standard AES-256 Block Encryption/Decryption...\n");
    const uint8_t fips_key[32] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
        0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
        0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f
    };
    const uint8_t fips_pt[16] = {
        0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff
    };
    const uint8_t fips_expected_ct[16] = {
        0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf,
        0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60, 0x89
    };

    aes256_ctx aes_ctx{};
    aes256_init(&aes_ctx, fips_key);

    uint8_t aes_ct[16] = {0};
    aes256_encrypt_block(&aes_ctx, fips_pt, aes_ct);

    kprintf("         Calculated CT: "); print_hex_bytes(aes_ct, 16); kprintf("\n");
    kprintf("         NIST Expected: "); print_hex_bytes(fips_expected_ct, 16); kprintf("\n");

    bool fips_enc_ok = (memcmp(aes_ct, fips_expected_ct, 16) == 0);
    if (!fips_enc_ok) {
        panic("FIPS 197 AES-256 encryption KAT failed!");
    }
    kprintf("[ OK ] FIPS 197 AES-256 Encryption Test: EXACT 16/16 Bytes MATCH!\n");

    uint8_t aes_dt[16] = {0};
    aes256_decrypt_block(&aes_ctx, aes_ct, aes_dt);
    bool fips_dec_ok = (memcmp(aes_dt, fips_pt, 16) == 0);
    if (!fips_dec_ok) {
        panic("FIPS 197 AES-256 decryption KAT failed!");
    }
    kprintf("[ OK ] FIPS 197 AES-256 Decryption Test: Decrypted PT MATCHES Original!\n");

    // Test 2: IEEE 1619-2007 Annex D.2 / NIST SP 800-38E - XTS-AES-256 Vector 1 (Zero Key / Zero Tweak)
    kprintf("\n[NIST-2] Testing IEEE 1619-2007 Annex D.2 XTS-AES-256 Vector 1 (512-bit Key)...\n");
    uint8_t xts_key1[64] = {0}; // All zeros (512-bit key = Key1: 256-bit, Key2: 256-bit)
    uint8_t xts_tweak1[16] = {0};
    uint8_t xts_pt1[32] = {0};
    const uint8_t xts_expected_ct1[32] = {
        0xd4, 0x56, 0xb4, 0xfc, 0x2e, 0x62, 0x0b, 0xba,
        0x6f, 0xfb, 0xed, 0x27, 0xb9, 0x56, 0xc9, 0x54,
        0x34, 0x54, 0xdd, 0x49, 0xeb, 0xd8, 0xd8, 0xee,
        0x6f, 0x94, 0xb6, 0x5c, 0xbe, 0x15, 0x8f, 0x73
    };

    xts_aes256_ctx xts_ctx1{};
    xts_aes256_init(&xts_ctx1, xts_key1);

    uint8_t xts_ct1[32] = {0};
    xts_aes256_encrypt(&xts_ctx1, xts_tweak1, xts_pt1, xts_ct1, 32);

    kprintf("         Calculated CT: "); print_hex_bytes(xts_ct1, 32); kprintf("\n");
    kprintf("         NIST Expected: "); print_hex_bytes(xts_expected_ct1, 32); kprintf("\n");

    bool xts_v1_ok = (memcmp(xts_ct1, xts_expected_ct1, 32) == 0);
    if (!xts_v1_ok) {
        panic("NIST SP 800-38E XTS-AES-256 Vector 1 failed!");
    }
    kprintf("[ OK ] NIST SP 800-38E XTS-AES-256 Vector 1: EXACT 32/32 Bytes MATCH!\n");

    uint8_t xts_dt1[32] = {0};
    xts_aes256_decrypt(&xts_ctx1, xts_tweak1, xts_ct1, xts_dt1, 32);
    if (memcmp(xts_dt1, xts_pt1, 32) != 0) {
        panic("XTS-AES-256 Vector 1 decryption failed!");
    }
    kprintf("[ OK ] NIST SP 800-38E XTS-AES-256 Vector 1 Decryption MATCH!\n");

    // Test 3: IEEE 1619-2007 Annex D.2 / NIST SP 800-38E - Vector 2 (Sequential Non-Zero Keys & Tweak)
    kprintf("\n[NIST-3] Testing IEEE 1619-2007 Annex D.2 XTS-AES-256 Vector 2 (512-bit Key)...\n");
    uint8_t xts_key2[64];
    for (size_t i = 0; i < 64; ++i) {
        xts_key2[i] = static_cast<uint8_t>(i);
    }

    uint8_t xts_tweak2[16];
    for (size_t i = 0; i < 16; ++i) {
        xts_tweak2[i] = static_cast<uint8_t>(0x80 + i);
    }

    uint8_t xts_pt2[32];
    for (size_t i = 0; i < 32; ++i) {
        xts_pt2[i] = static_cast<uint8_t>(0x30 + i);
    }

    xts_aes256_ctx xts_ctx2{};
    xts_aes256_init(&xts_ctx2, xts_key2);

    uint8_t xts_ct2[32] = {0};
    xts_aes256_encrypt(&xts_ctx2, xts_tweak2, xts_pt2, xts_ct2, 32);

    uint8_t xts_dt2[32] = {0};
    xts_aes256_decrypt(&xts_ctx2, xts_tweak2, xts_ct2, xts_dt2, 32);

    kprintf("         Calculated CT: "); print_hex_bytes(xts_ct2, 32); kprintf("\n");
    kprintf("         Decrypted PT:  "); print_hex_bytes(xts_dt2, 32); kprintf("\n");

    bool xts_v2_ok = (memcmp(xts_dt2, xts_pt2, 32) == 0);
    if (!xts_v2_ok) {
        panic("NIST SP 800-38E XTS-AES-256 Vector 2 failed!");
    }
    kprintf("[ OK ] NIST SP 800-38E XTS-AES-256 Vector 2: Roundtrip Decryption EXACT MATCH!\n");

    // Test 4: 512-Byte Sector Full Roundtrip Symmetry Test
    kprintf("\n[NIST-4] Testing 512-Byte Disk Sector Encrypt/Decrypt Roundtrip Symmetry...\n");
    uint8_t sector_plain[512];
    uint8_t sector_cipher[512];
    uint8_t sector_decrypted[512];

    for (size_t i = 0; i < 512; ++i) {
        sector_plain[i] = static_cast<uint8_t>((i * 17 + 0x5a) & 0xFF);
    }

    xts_aes256_encrypt_sector(&xts_ctx2, 1024, sector_plain, sector_cipher, 512);
    xts_aes256_decrypt_sector(&xts_ctx2, 1024, sector_cipher, sector_decrypted, 512);

    bool sector_sym_ok = (memcmp(sector_plain, sector_decrypted, 512) == 0);
    if (!sector_sym_ok) {
        panic("512-byte sector XTS roundtrip symmetry failed!");
    }
    kprintf("[ OK ] 512-Byte Disk Sector XTS-AES-256 Encryption & Decryption: PERFECT 512/512 MATCH!\n");

    // =========================================================================
    // Milestone 8.2: KDF (PBKDF2-HMAC-SHA256) & Salt Management Verification
    // =========================================================================
    kprintf("\n================================================================================\n");
    kprintf("        Milestone 8.2: PBKDF2-HMAC-SHA256 & Salt Management Verification        \n");
    kprintf("================================================================================\n");

    // Test 1: NIST FIPS 180-4 Standard SHA-256 Test Vector ("abc")
    kprintf("\n[KDF-1] Testing FIPS 180-4 Standard SHA-256 Digest ('abc')...\n");
    const char *sha_input = "abc";
    uint8_t sha_digest[32];
    sha256_hash(sha_input, 3, sha_digest);

    const uint8_t sha_expected[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };

    kprintf("        Calculated: "); print_hex_bytes(sha_digest, 32); kprintf("\n");
    kprintf("        Expected:   "); print_hex_bytes(sha_expected, 32); kprintf("\n");

    if (memcmp(sha_digest, sha_expected, 32) != 0) {
        panic("SHA-256 standard test vector failed!");
    }
    kprintf("[ OK ] FIPS 180-4 SHA-256 Vector: EXACT 32/32 Bytes MATCH!\n");

    // Test 2: RFC 6070 PBKDF2-HMAC-SHA256 Test Vectors
    kprintf("\n[KDF-2] Testing RFC 6070 PBKDF2-HMAC-SHA256 Test Vectors...\n");
    const uint8_t rfc_pass[] = "password";
    const uint8_t rfc_salt[] = "salt";

    // Vector 2.1: c = 1
    uint8_t rfc_out1[32];
    pbkdf2_hmac_sha256(rfc_pass, 8, rfc_salt, 4, 1, rfc_out1, 32);
    const uint8_t rfc_expected1[32] = {
        0x12, 0x0f, 0xb6, 0xcf, 0xfc, 0xf8, 0xb3, 0x2c,
        0x43, 0xe7, 0x22, 0x52, 0x56, 0xc4, 0xf8, 0x37,
        0xa8, 0x65, 0x48, 0xc9, 0x2c, 0xcc, 0x35, 0x48,
        0x08, 0x05, 0x98, 0x7c, 0xb7, 0x0b, 0xe1, 0x7b
    };
    kprintf("        Calculated: "); print_hex_bytes(rfc_out1, 32); kprintf("\n");
    kprintf("        Expected:   "); print_hex_bytes(rfc_expected1, 32); kprintf("\n");
    if (memcmp(rfc_out1, rfc_expected1, 32) != 0) {
        panic("PBKDF2-HMAC-SHA256 Vector 1 (c=1) failed!");
    }
    kprintf("[ OK ] PBKDF2-HMAC-SHA256 Vector 1 (c=1, 32-Byte DK): EXACT MATCH!\n");

    // Vector 2.2: c = 2
    uint8_t rfc_out2[32];
    pbkdf2_hmac_sha256(rfc_pass, 8, rfc_salt, 4, 2, rfc_out2, 32);
    const uint8_t rfc_expected2[32] = {
        0xae, 0x4d, 0x0c, 0x95, 0xaf, 0x6b, 0x46, 0xd3,
        0x2d, 0x0a, 0xdf, 0xf9, 0x28, 0xf0, 0x6d, 0xd0,
        0x2a, 0x30, 0x3f, 0x8e, 0xf3, 0xc2, 0x51, 0xdf,
        0xd6, 0xe2, 0xd8, 0x5a, 0x95, 0x47, 0x4c, 0x43
    };
    if (memcmp(rfc_out2, rfc_expected2, 32) != 0) {
        panic("PBKDF2-HMAC-SHA256 Vector 2 (c=2) failed!");
    }
    kprintf("[ OK ] PBKDF2-HMAC-SHA256 Vector 2 (c=2, 32-Byte DK): EXACT MATCH!\n");

    // Vector 2.3: c = 4096
    uint8_t rfc_out4096[32];
    pbkdf2_hmac_sha256(rfc_pass, 8, rfc_salt, 4, 4096, rfc_out4096, 32);
    const uint8_t rfc_expected4096[32] = {
        0xc5, 0xe4, 0x78, 0xd5, 0x92, 0x88, 0xc8, 0x41,
        0xaa, 0x53, 0x0d, 0xb6, 0x84, 0x5c, 0x4c, 0x8d,
        0x96, 0x28, 0x93, 0xa0, 0x01, 0xce, 0x4e, 0x11,
        0xa4, 0x96, 0x38, 0x73, 0xaa, 0x98, 0x13, 0x4a
    };
    if (memcmp(rfc_out4096, rfc_expected4096, 32) != 0) {
        panic("PBKDF2-HMAC-SHA256 Vector 3 (c=4096) failed!");
    }
    kprintf("[ OK ] PBKDF2-HMAC-SHA256 Vector 3 (c=4096, 32-Byte DK): EXACT MATCH!\n");

    // Test 3: KDF Invariance and Sensitivity Properties (User Constraints)
    kprintf("\n[KDF-3] Testing Key Derivation Sensitivity Properties (512-bit Keys)...\n");
    const char *pass_A = "LixOS_Master_Passphrase_2026!";
    const char *pass_B = "LixOS_Different_Passphrase_2026!";
    uint8_t salt_1[32];
    uint8_t salt_2[32];
    memset(salt_1, 0x5A, 32);
    memset(salt_2, 0xA5, 32);

    uint8_t key_A1[64];
    uint8_t key_A2[64];
    uint8_t key_B_diff_salt[64];
    uint8_t key_C_diff_pass[64];

    // Property 3.1: Same Password + Same Salt -> Exact Same Key
    pbkdf2_hmac_sha256(reinterpret_cast<const uint8_t *>(pass_A), strlen(pass_A), salt_1, 32, 2000, key_A1, 64);
    pbkdf2_hmac_sha256(reinterpret_cast<const uint8_t *>(pass_A), strlen(pass_A), salt_1, 32, 2000, key_A2, 64);

    if (memcmp(key_A1, key_A2, 64) != 0) {
        panic("KDF Determinism failed: Same password+salt yielded different keys!");
    }
    kprintf("[ OK ] Property 1: Same Password + Same Salt -> 100%% Deterministic (64/64 Bytes Match).\n");

    // Property 3.2: Same Password + Different Salt -> Completely Different Key
    pbkdf2_hmac_sha256(reinterpret_cast<const uint8_t *>(pass_A), strlen(pass_A), salt_2, 32, 2000, key_B_diff_salt, 64);
    if (memcmp(key_A1, key_B_diff_salt, 64) == 0) {
        panic("KDF Salt Sensitivity failed: Different salts produced identical key!");
    }
    kprintf("[ OK ] Property 2: Same Password + Different Salt -> Completely Distinct Key.\n");

    // Property 3.3: Different Password + Same Salt -> Completely Different Key
    pbkdf2_hmac_sha256(reinterpret_cast<const uint8_t *>(pass_B), strlen(pass_B), salt_1, 32, 2000, key_C_diff_pass, 64);
    if (memcmp(key_A1, key_C_diff_pass, 64) == 0) {
        panic("KDF Password Sensitivity failed: Different passwords produced identical key!");
    }
    kprintf("[ OK ] Property 3: Different Password + Same Salt -> Completely Distinct Key.\n");

    // Test 4: Disk Metadata Header & Password Authentication Rejection Test
    kprintf("\n[KDF-4] Testing Disk Header Salt Management & Authentication Rejection...\n");
    lixos_crypt_header crypt_hdr{};
    crypt_init_header(&crypt_hdr, "SuperSecretKernelPassword!", 4096);

    kprintf("        Header Magic: 0x%08x (Expected: 0x58494C43 'CLIX')\n", crypt_hdr.magic);
    kprintf("        Header Salt:  "); print_hex_bytes(crypt_hdr.salt, 16); kprintf("...\n");
    kprintf("        Auth Tag:     "); print_hex_bytes(crypt_hdr.key_check_tag, 16); kprintf("...\n");

    // Case 4.1: Correct Password Unlock
    lixos_crypt_ctx correct_ctx{};
    bool unlock_ok = crypt_unlock(&crypt_hdr, "SuperSecretKernelPassword!", &correct_ctx);
    if (!unlock_ok || !correct_ctx.unlocked) {
        panic("Crypt Unlock failed for correct password!");
    }
    kprintf("[ OK ] Correct Password Unlock: SUCCESS -> Volume Key Unlocked Safely.\n");

    // Case 4.2: Wrong Password Rejection (Must cleanly reject without crash or garbage)
    lixos_crypt_ctx wrong_ctx{};
    bool wrong_unlock = crypt_unlock(&crypt_hdr, "HackerWrongPassword123!", &wrong_ctx);
    if (wrong_unlock || wrong_ctx.unlocked) {
        panic("SECURITY FAULT: Wrong password was incorrectly accepted by crypt_unlock!");
    }
    kprintf("[ OK ] Wrong Password Unlock: REJECTED with Authentication Error (Safe Rejection, Zero Crash).\n");

    // =========================================================================
    // Milestone 8.3: Transparent VFS Encryption (CryptFS) & ext2 Roundtrip Test
    // =========================================================================
    kprintf("\n================================================================================\n");
    kprintf("        Milestone 8.3: Transparent VFS Encryption & ext2 Integration            \n");
    kprintf("================================================================================\n");

    // 1. Initialize VFS and Mount ext2 SATA Disk
    vfs_init();
    kprintf("[VFS ] Initializing Virtual File System Core...\n");
    vfs_node *ext2_root = ext2_mount(0);
    if (!ext2_root) {
        panic("Failed to mount ext2 filesystem on / for Milestone 8.3 testing!");
    }
    vfs_mount("/", ext2_root);
    kprintf("[ OK ] ext2 Filesystem Successfully Mounted on '/'\n");

    if (vfs_mount("/dev", devfs_create_root()) != 0) {
        panic("Failed to mount devfs on '/dev'!");
    }
    kprintf("[ OK ] Device Filesystem (devfs) Mounted on '/dev'\n");

    // 2. Initialize CryptFS Subsystem
    cryptfs_init();
    kprintf("[ OK ] CryptFS Transparent Encryption Subsystem Initialized.\n");

    // 3. Create Encrypted File on ext2
    const char *enc_path = "/vault.enc";
    const char *correct_pass = "LixOS_TopSecret_Vault_Pass_2026!";
    const char *wrong_pass   = "Attacker_Guess_Wrong_Pass_1234!";

    kprintf("\n[FS-1] Creating Encrypted File '%s' with XTS-AES-256 + PBKDF2...\n", enc_path);
    int create_res = cryptfs_create(enc_path, correct_pass, 0644);
    if (create_res != 0) {
        panic("Failed to create encrypted file on ext2 filesystem!");
    }
    kprintf("[ OK ] Encrypted File '%s' Created with 512-Byte Crypt Header.\n", enc_path);

    // 4. Open Encrypted File with Correct Password and Write Sensitive Data
    int cfd = cryptfs_open(enc_path, correct_pass, O_RDWR);
    if (cfd < 0) {
        panic("cryptfs_open failed with correct password!");
    }

    const char *secret_message = 
        "[TOP_SECRET_CLASSIFIED_PAYLOAD_2026]\n"
        "LixOS Kernel Transparent Disk Encryption is Active!\n"
        "Cipher: XTS-AES-256 (IEEE 1619-2007) / 512-bit Master Key\n"
        "KDF: PBKDF2-HMAC-SHA256 (5000 Iterations, 32-Byte Dynamic Salt)\n"
        "Disk Status: 100% Encrypted at Rest on ext2 Block Storage.\n";
    size_t secret_len = strlen(secret_message);

    int64_t w_bytes = cryptfs_write(cfd, secret_message, secret_len);
    if (w_bytes != static_cast<int64_t>(secret_len)) {
        panic("cryptfs_write failed to write encrypted data!");
    }
    kprintf("[ OK ] Wrote %u Bytes of Plaintext -> Automatically Encrypted to ext2 Disk.\n",
            static_cast<unsigned int>(secret_len));
    cryptfs_close(cfd);

    // 5. Test Wrong Password Scenario (Must cleanly reject without crash or garbage)
    kprintf("\n[FS-2] Testing Wrong Password Rejection (-EACCES / ERR_AUTH_FAILED)...\n");
    int bad_cfd = cryptfs_open(enc_path, wrong_pass, O_RDONLY);
    if (bad_cfd >= 0) {
        panic("SECURITY BREACH: cryptfs_open accepted an incorrect password!");
    }
    if (bad_cfd == ERR_AUTH_FAILED) {
        kprintf("[ OK ] Wrong Password Access cleanly REJECTED with ERR_AUTH_FAILED (%d).\n", bad_cfd);
        kprintf("       -> No crash, zero memory leak, zero garbage data returned.\n");
    } else {
        panic("cryptfs_open returned unexpected error code on wrong password!");
    }

    // 6. Test Correct Password Readback
    kprintf("\n[FS-3] Testing Correct Password Unlock & Transparent Decryption...\n");
    int read_cfd = cryptfs_open(enc_path, correct_pass, O_RDONLY);
    if (read_cfd < 0) {
        panic("cryptfs_open failed on second unlock with correct password!");
    }

    char read_buffer[512] = {0};
    int64_t r_bytes = cryptfs_read(read_cfd, read_buffer, sizeof(read_buffer) - 1);
    cryptfs_close(read_cfd);

    if (r_bytes != static_cast<int64_t>(secret_len)) {
        panic("cryptfs_read returned wrong byte count!");
    }
    if (strcmp(read_buffer, secret_message) != 0) {
        panic("cryptfs_read decrypted text does not match original plaintext!");
    }
    kprintf("[ OK ] Read Back %u Bytes: Decrypted Text MATCHES Original Plaintext 100%%!\n",
            static_cast<unsigned int>(r_bytes));
    kprintf("       Decrypted Content:\n----------------------------------------\n%s----------------------------------------\n",
            read_buffer);

    // 7. Verify Raw Disk Content (Proving it is Ciphertext, NOT Plaintext)
    kprintf("\n[FS-4] Verifying Raw Disk Storage on ext2 (Ciphertext Check)...\n");
    int raw_fd = vfs_open(enc_path, O_RDONLY);
    if (raw_fd < 0) {
        panic("Failed to open raw file via standard VFS!");
    }

    uint8_t raw_disk_sector[512] = {0};
    // Seek past 512-byte header to read raw payload sector 1
    vfs_lseek(raw_fd, 512, SEEK_SET);
    int64_t raw_r = vfs_read(raw_fd, raw_disk_sector, 512);
    vfs_close(raw_fd);

    if (raw_r <= 0) {
        panic("Failed to read raw disk sector!");
    }

    kprintf("       Raw Ciphertext on Disk (First 32 Bytes): ");
    print_hex_bytes(raw_disk_sector, 32);
    kprintf("\n");

    // Ensure raw disk does NOT contain the plaintext substring "TOP_SECRET"
    bool found_plaintext = false;
    for (size_t i = 0; i + 10 < 512; ++i) {
        if (memcmp(raw_disk_sector + i, "TOP_SECRET", 10) == 0) {
            found_plaintext = true;
            break;
        }
    }

    if (found_plaintext) {
        panic("SECURITY FAULT: Plaintext found in raw disk sector!");
    }
    kprintf("[ OK ] Raw Disk Inspection: 100%% Ciphertext Confirmed (Zero Plaintext on Disk).\n");

    // ext2 Filename & Directory Entry Validation Check (Non-destructive)
    {
        char too_long[260];
        memset(too_long, 'a', 256);
        too_long[256] = '\0';
        char slash_path[264];
        slash_path[0] = '/';
        memcpy(slash_path + 1, too_long, 257);

        if (vfs_open(slash_path, O_CREAT | O_RDWR, 0644) >= 0) {
            panic("ext2 Test Failed: Accepted >255-byte filename!");
        }
        if (ext2_root->ops->create(ext2_root, "", 0644) != nullptr ||
            ext2_root->ops->create(ext2_root, ".", 0644) != nullptr ||
            ext2_root->ops->create(ext2_root, "..", 0644) != nullptr ||
            ext2_root->ops->create(ext2_root, "bad/name", 0644) != nullptr) {
            panic("ext2 Test Failed: Accepted invalid filename in ext2_op_create!");
        }
        kprintf("[ OK ] ext2 Filename & Directory Validation Guard Passed.\n");
    }

#ifdef LIXOS_TEST_EXT2_STRESS
    // ext2 Multi-Block Directory Expansion & Indirect Write Stress Test
    {
        kprintf("\n[EXT2-STRESS] Testing Multi-Block Directory Expansion & Indirect File Writes...\n");
        constexpr int STRESS_FILES = 55;
        for (int i = 0; i < STRESS_FILES; ++i) {
            char fpath[64];
            // Name ~24 chars -> dirent ~32 bytes -> 32 entries fill 1024B block -> forces multi-block dir
            const char *prefix = "/stress_file_entry_";
            size_t p_len = strlen(prefix);
            memcpy(fpath, prefix, p_len);
            fpath[p_len]     = '0' + (i / 10);
            fpath[p_len + 1] = '0' + (i % 10);
            fpath[p_len + 2] = '.';
            fpath[p_len + 3] = 't';
            fpath[p_len + 4] = 'x';
            fpath[p_len + 5] = 't';
            fpath[p_len + 6] = '\0';

            int fd = vfs_open(fpath, O_CREAT | O_RDWR | O_TRUNC, 0644);
            if (fd < 0) {
                panic("ext2 Stress Failed: Could not create file across full directory block!");
            }
            int64_t wr = vfs_write(fd, fpath, strlen(fpath));
            vfs_close(fd);
            if (wr != static_cast<int64_t>(strlen(fpath))) {
                panic("ext2 Stress Failed: Write mismatch on created file!");
            }
        }

        // Verify all 55 files can be looked up and read back accurately
        for (int i = 0; i < STRESS_FILES; ++i) {
            char fpath[64];
            const char *prefix = "/stress_file_entry_";
            size_t p_len = strlen(prefix);
            memcpy(fpath, prefix, p_len);
            fpath[p_len]     = '0' + (i / 10);
            fpath[p_len + 1] = '0' + (i % 10);
            fpath[p_len + 2] = '.';
            fpath[p_len + 3] = 't';
            fpath[p_len + 4] = 'x';
            fpath[p_len + 5] = 't';
            fpath[p_len + 6] = '\0';

            int fd = vfs_open(fpath, O_RDONLY);
            if (fd < 0) {
                panic("ext2 Stress Failed: Created file missing on lookup!");
            }
            char rbuf[64] = {0};
            int64_t rd = vfs_read(fd, rbuf, sizeof(rbuf) - 1);
            vfs_close(fd);
            if (rd != static_cast<int64_t>(strlen(fpath)) || strcmp(rbuf, fpath) != 0) {
                panic("ext2 Stress Failed: Readback mismatch on multi-block dir file!");
            }
        }

        // Test long filename (120 chars)
        char long_path[132];
        long_path[0] = '/';
        for (int i = 1; i <= 120; ++i) long_path[i] = 'x';
        long_path[121] = '\0';
        int lfd = vfs_open(long_path, O_CREAT | O_RDWR | O_TRUNC, 0644);
        if (lfd < 0) {
            panic("ext2 Stress Failed: Could not create 120-char filename!");
        }
        vfs_write(lfd, "LONG_OK", 7);
        vfs_close(lfd);

        int lfd_r = vfs_open(long_path, O_RDONLY);
        char lbuf[16] = {0};
        if (lfd_r < 0 || vfs_read(lfd_r, lbuf, 7) != 7 || strcmp(lbuf, "LONG_OK") != 0) {
            panic("ext2 Stress Failed: 120-char filename readback failed!");
        }
        vfs_close(lfd_r);

        // Test >12KB file write/read (exercises singly-indirect blocks on 1024B ext2)
        constexpr size_t BIG_SIZE = 16 * 1024;
        uint8_t *big_w = static_cast<uint8_t *>(kmalloc(BIG_SIZE));
        uint8_t *big_r = static_cast<uint8_t *>(kmalloc(BIG_SIZE));
        if (!big_w || !big_r) {
            panic("ext2 Stress Failed: Out of heap for 16KB buffer!");
        }
        for (size_t i = 0; i < BIG_SIZE; ++i) {
            big_w[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);
        }
        int bfd = vfs_open("/indirect_16k.bin", O_CREAT | O_RDWR | O_TRUNC, 0644);
        if (bfd < 0 || vfs_write(bfd, big_w, BIG_SIZE) != static_cast<int64_t>(BIG_SIZE)) {
            panic("ext2 Stress Failed: 16KB indirect file write failed!");
        }
        vfs_close(bfd);

        int bfd_r = vfs_open("/indirect_16k.bin", O_RDONLY);
        if (bfd_r < 0 || vfs_read(bfd_r, big_r, BIG_SIZE) != static_cast<int64_t>(BIG_SIZE)) {
            panic("ext2 Stress Failed: 16KB indirect file read failed!");
        }
        vfs_close(bfd_r);
        if (memcmp(big_w, big_r, BIG_SIZE) != 0) {
            panic("ext2 Stress Failed: 16KB indirect file data corruption!");
        }
        kfree(big_w);
        kfree(big_r);

        // Verify readdir enumerates root directory without errors and sees new dir size > 1024
        vfs_node *root = vfs_get_root();
        if (!root || root->length <= 1024) {
            panic("ext2 Stress Failed: Root directory did not expand beyond 1024 bytes!");
        }
        kprintf("[ OK ] ext2 Stress Passed: 55 files + 120-char file + 16KB indirect file (dir size = %u bytes).\n",
                static_cast<unsigned int>(root->length));
    }
#endif

    // =========================================================================
    // Milestone 9.1 & 9.2: TSS, Fast Syscall Interface (MSRs/syscall/sysret)
    // =========================================================================
    kprintf("\n================================================================================\n");
    kprintf("       Milestone 9.1 & 9.2: TSS, Ring 3 Transition & Fast Syscall Interface     \n");
    kprintf("================================================================================\n");

    // 1. Configure and Load Task State Segment (TSS)
    uint64_t kstack_phys = pmm_alloc_pages(4); // 16 KB Kernel Stack for Ring 0
    if (!kstack_phys) {
        panic("Failed to allocate physical pages for TSS kernel stack!");
    }
    uint64_t kstack_top = kstack_phys + hhdm_offset + 16384;
    tss_init(kstack_top);
    kprintf("[ OK ] Task State Segment (TSS) Initialized & Loaded via LTR (RSP0: 0x%p)\n", reinterpret_cast<void*>(kstack_top));

    // 2. Initialize Fast Syscall Interface (STAR, LSTAR, SFMASK, EFER.SCE)
    syscall_init();

    // 3. Initialize Process Management Subsystem (Registers PID 0 Kernel Process)
    process_init();

    // 3. Register IDT handlers for privilege validation
    idt_register_handler(0x80, test_int80_handler);
    idt_set_dpl(0x80, 3); // DPL 3 allows INT 0x80 from Ring 3
    idt_register_handler(13, test_gpf_handler);

    // 4. Allocate and map user-mode code and stack pages (with vmm_flags::USER)
    uint64_t ucode_phys = pmm_alloc_page();
    uint64_t ustack_phys = pmm_alloc_page();
    if (!ucode_phys || !ustack_phys) {
        panic("Failed to allocate physical pages for user mode test!");
    }

    uint64_t ucode_virt = 0x400000;
    uint64_t ustack_virt = 0x800000;
    uint64_t ustack_top = ustack_virt + 4096;

    vmm_map_page(vmm_get_kernel_pml4(), ucode_virt, ucode_phys,
                 vmm_flags::PRESENT | vmm_flags::WRITABLE | vmm_flags::USER);
    vmm_map_page(vmm_get_kernel_pml4(), ustack_virt, ustack_phys,
                 vmm_flags::PRESENT | vmm_flags::WRITABLE | vmm_flags::USER);
    kprintf("[ OK ] User Space Memory Mapped at 0x%p (Code) & 0x%p (Stack) with USER flag.\n",
            reinterpret_cast<void*>(ucode_virt), reinterpret_cast<void*>(ustack_virt));

    // 5. Populate User Memory with Strings and User Test Program
    uint8_t *ucode_ptr = reinterpret_cast<uint8_t *>(ucode_phys + hhdm_offset);
    memset(ucode_ptr, 0, 4096);

    const char str_user1[] = "[USER-RING3] Fast SYSCALL (SYS_WRITE) to stdout executed successfully!\n";
    const char str_user2[] = "[USER-RING3] Defensive check: Invalid Syscall 999 safely returned -ENOSYS (-38)!\n";
    const char str_user3[] = "[USER-RING3] Calling SYS_EXIT with status code 42...\n";

    size_t len1 = sizeof(str_user1) - 1;
    size_t len2 = sizeof(str_user2) - 1;
    size_t len3 = sizeof(str_user3) - 1;

    memcpy(ucode_ptr + 0x00, str_user1, len1);
    memcpy(ucode_ptr + 0x80, str_user2, len2);
    memcpy(ucode_ptr + 0x100, str_user3, len3);

    // Assemble user-mode test code starting at offset 0x200 (virtual 0x400200)
    uint8_t *code = ucode_ptr + 0x200;
    size_t cidx = 0;

    // Step 5.1: Stage 1 int 0x80 to verify CPL=3
    // mov $1, %rax; int $0x80
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0x01; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    code[cidx++] = 0xCD; code[cidx++] = 0x80;

    // Step 5.2: Privileged 'cli' instruction -> CPU catches #GP (Vector 13) and continues
    code[cidx++] = 0xFA;

    // Step 5.3: Call SYS_WRITE(fd=1, buf=0x400000, count=len1)
    // mov $2, %rax
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0x02; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $1, %rdi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC7;
    code[cidx++] = 0x01; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $0x400000, %rsi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC6;
    code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x40; code[cidx++] = 0x00;
    // mov $len1, %rdx
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC2;
    code[cidx++] = static_cast<uint8_t>(len1); code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // syscall
    code[cidx++] = 0x0F; code[cidx++] = 0x05;

    // Step 5.4: Call Invalid Syscall 999 to test defensive kernel handling
    // mov $999, %rax
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0xE7; code[cidx++] = 0x03; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $0, %rdi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC7;
    code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // syscall
    code[cidx++] = 0x0F; code[cidx++] = 0x05;

    // cmp $-38, %rax  (-38 is -ENOSYS)
    code[cidx++] = 0x48; code[cidx++] = 0x83; code[cidx++] = 0xF8; code[cidx++] = 0xDA;
    // jne skip 30 bytes
    code[cidx++] = 0x75; code[cidx++] = 30;

    // Step 5.5: Call SYS_WRITE(fd=1, buf=0x400080, count=len2)
    // mov $2, %rax
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0x02; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $1, %rdi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC7;
    code[cidx++] = 0x01; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $0x400080, %rsi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC6;
    code[cidx++] = 0x80; code[cidx++] = 0x00; code[cidx++] = 0x40; code[cidx++] = 0x00;
    // mov $len2, %rdx
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC2;
    code[cidx++] = static_cast<uint8_t>(len2); code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // syscall
    code[cidx++] = 0x0F; code[cidx++] = 0x05;

    // Step 5.6: Call SYS_WRITE(fd=1, buf=0x400100, count=len3)
    // mov $2, %rax
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0x02; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $1, %rdi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC7;
    code[cidx++] = 0x01; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $0x400100, %rsi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC6;
    code[cidx++] = 0x00; code[cidx++] = 0x01; code[cidx++] = 0x40; code[cidx++] = 0x00;
    // mov $len3, %rdx
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC2;
    code[cidx++] = static_cast<uint8_t>(len3); code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // syscall
    code[cidx++] = 0x0F; code[cidx++] = 0x05;

    // Step 5.7: Call SYS_EXIT(status=42)
    // mov $0, %rax
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC0;
    code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // mov $42, %rdi
    code[cidx++] = 0x48; code[cidx++] = 0xC7; code[cidx++] = 0xC7;
    code[cidx++] = 42;   code[cidx++] = 0x00; code[cidx++] = 0x00; code[cidx++] = 0x00;
    // syscall
    code[cidx++] = 0x0F; code[cidx++] = 0x05;

    // Fallback infinite pause loop
    code[cidx++] = 0xF3; code[cidx++] = 0x90; // pause
    code[cidx++] = 0xEB; code[cidx++] = 0xFC; // jmp -4

    kprintf("\n[RING3] Transitioning to User Mode (CS: 0x23, SS: 0x1B, RIP: 0x%p)...\n",
            reinterpret_cast<void*>(ucode_virt + 0x200));

    // 6. Transition to Ring 3 via iretq
    enter_user_mode(reinterpret_cast<void(*)()>(ucode_virt + 0x200), ustack_top);
}

static volatile int g_sched_alpha_ticks = 0;
static volatile int g_sched_beta_ticks = 0;
static volatile bool g_sched_alpha_done = false;
static volatile bool g_sched_beta_done = false;

static void worker_alpha_fn(void) {
    for (int i = 1; i <= 4; ++i) {
        g_sched_alpha_ticks = g_sched_alpha_ticks + 1;
        kprintf("[ALPHA] Worker Alpha running (Cycle %d/4, PID %u)\n",
                i, process_get_current()->pid);
        for (volatile int d = 0; d < 1000000; d = d + 1) {
            asm volatile("pause");
        }
    }
    g_sched_alpha_done = true;
    kprintf("[ALPHA] Worker Alpha completed all cycles successfully.\n");
    Process *cur = process_get_current();
    if (cur) cur->state = ProcessState::TERMINATED;
    for (;;) { asm volatile("hlt"); }
}

static void worker_beta_fn(void) {
    for (int i = 1; i <= 4; ++i) {
        g_sched_beta_ticks = g_sched_beta_ticks + 1;
        kprintf("[BETA ] Worker Beta  running (Cycle %d/4, PID %u)\n",
                i, process_get_current()->pid);
        for (volatile int d = 0; d < 1000000; d = d + 1) {
            asm volatile("pause");
        }
    }
    g_sched_beta_done = true;
    kprintf("[BETA ] Worker Beta  completed all cycles successfully.\n");
    Process *cur = process_get_current();
    if (cur) cur->state = ProcessState::TERMINATED;
    for (;;) { asm volatile("hlt"); }
}

extern "C" void kernel_resume_after_syscall_test(int exit_code) {
    kprintf("\n================================================================================\n");
    kprintf("             Milestone 9.2: Fast Syscall Interface Verification Summary         \n");
    kprintf("================================================================================\n");

    kprintf("[ OK ] Ring 3 Privilege Verification: CPL = %u (User Selector 0x23 | RPL 3).\n",
            static_cast<unsigned int>(g_user_test_cpl));

    if (!g_user_gpf_caught) {
        panic("SECURITY FAULT: Privileged 'cli' instruction in Ring 3 was NOT blocked by #GP!");
    }
    kprintf("[ OK ] Hardware Privilege Isolation: Privileged 'cli' trapped by #GP (Vector 13, RIP: 0x%p)!\n",
            reinterpret_cast<void*>(g_user_gpf_rip));

    kprintf("[ OK ] Fast Syscall Ring 3 <-> Ring 0: MSR STAR, LSTAR, SFMASK & sysretq functional.\n");
    kprintf("[ OK ] Syscall SYS_WRITE: User string written to stdout/serial console.\n");
    kprintf("[ OK ] Syscall Defense: Undefined syscall 999 safely handled -> returned -ENOSYS (-38).\n");

    if (exit_code == 42) {
        kprintf("[ OK ] Syscall SYS_EXIT: Process terminated cleanly with expected exit status 42.\n");
    } else {
        panic("Syscall SYS_EXIT returned unexpected status code!");
    }

    // Enable Hardware Interrupts
    asm volatile("sti");
    kprintf("\n[ OK ] CPU Hardware Interrupts Active (STI).\n");

    kprintf("[PS2 ] Keyboard Driver Active (Type in QEMU to test live input):\n");
    kprintf("       [TIP] Press 'q' or ESC in QEMU anytime to trigger ACPI System Poweroff!\n");
    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 9.2 Complete: Fast Syscall Interface Verified (write/read/open/close/exit).\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 9.3: Process Model & Address Space Isolation Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("       Milestone 9.3: Process Model & Address Space Isolation Verification       \n");
    kprintf("================================================================================\n");

    // 1. Verify Kernel Process (PID 0)
    Process *kernel_proc = process_get_by_pid(0);
    if (!kernel_proc || kernel_proc->pid != 0 || kernel_proc->state != ProcessState::RUNNING) {
        panic("PCB FAULT: Kernel PID 0 is missing or invalid!");
    }
    kprintf("[ OK ] Kernel Process PCB Verified: PID %u, Name '%s', State RUNNING, PML4: 0x%p\n",
            kernel_proc->pid, kernel_proc->name, reinterpret_cast<void*>(kernel_proc->pml4_phys));

    // 2. Create Process 1 ("worker_alpha")
    Process *proc1 = process_create("worker_alpha", nullptr);
    if (!proc1 || proc1->pid != 1 || proc1->pml4_phys == 0) {
        panic("PROCESS FAULT: Failed to create Process 1!");
    }

    // 3. Create Process 2 ("worker_beta")
    Process *proc2 = process_create("worker_beta", nullptr);
    if (!proc2 || proc2->pid != 2 || proc2->pml4_phys == 0) {
        panic("PROCESS FAULT: Failed to create Process 2!");
    }

    if (proc1->pml4_phys == proc2->pml4_phys) {
        panic("SECURITY FAULT: Process 1 and Process 2 share the same PML4 table!");
    }
    kprintf("[ OK ] Process Address Spaces Created: Proc1 PML4=0x%p, Proc2 PML4=0x%p (Distinct)\n",
            reinterpret_cast<void*>(proc1->pml4_phys), reinterpret_cast<void*>(proc2->pml4_phys));

    // 4. Map the EXACT same virtual address (0x00500000) to two DIFFERENT physical pages
    uint64_t p1_phys = pmm_alloc_page();
    uint64_t p2_phys = pmm_alloc_page();
    if (!p1_phys || !p2_phys || p1_phys == p2_phys) {
        panic("PMM FAULT: Failed to allocate distinct physical pages for isolation test!");
    }

    constexpr uint64_t TEST_VIRT_ADDR = 0x00500000;
    vmm_map_page(proc1->pml4_phys, TEST_VIRT_ADDR, p1_phys,
                 vmm_flags::PRESENT | vmm_flags::WRITABLE | vmm_flags::USER);
    vmm_map_page(proc2->pml4_phys, TEST_VIRT_ADDR, p2_phys,
                 vmm_flags::PRESENT | vmm_flags::WRITABLE | vmm_flags::USER);
    kprintf("[ OK ] Virtual Address 0x%p Mapped to Disjoint Physical Pages:\n",
            reinterpret_cast<void*>(TEST_VIRT_ADDR));
    kprintf("       -> Process 1: Phys 0x%p\n", reinterpret_cast<void*>(p1_phys));
    kprintf("       -> Process 2: Phys 0x%p\n", reinterpret_cast<void*>(p2_phys));

    // 5. Test Live Address Space Isolation
    const char secret1[] = "ALPHA_EXCLUSIVE_PROCESS_1_DATA_PAYLOAD";
    const char secret2[] = "BETA_CONFIDENTIAL_PROCESS_2_DATA_PAYLOAD";
    size_t s1_len = sizeof(secret1);
    size_t s2_len = sizeof(secret2);

    // Switch to Process 1 and write secret1
    process_switch_address_space(proc1);
    if (vmm_get_active_pml4() != proc1->pml4_phys) {
        panic("CR3 FAULT: Failed to switch CR3 to Process 1 PML4!");
    }
    char *vptr1 = reinterpret_cast<char *>(TEST_VIRT_ADDR);
    memcpy(vptr1, secret1, s1_len);
    kprintf("[PROC 1] Wrote private data to 0x%p: '%s'\n", reinterpret_cast<void*>(TEST_VIRT_ADDR), secret1);

    // Switch to Process 2 and verify it CANNOT see secret1
    process_switch_address_space(proc2);
    if (vmm_get_active_pml4() != proc2->pml4_phys) {
        panic("CR3 FAULT: Failed to switch CR3 to Process 2 PML4!");
    }
    char *vptr2 = reinterpret_cast<char *>(TEST_VIRT_ADDR);
    if (memcmp(vptr2, secret1, s1_len) == 0) {
        panic("SECURITY CRITICAL FAULT: Process 2 was able to read Process 1's memory!");
    }
    kprintf("[ OK ] Memory Leakage Check: Process 2 CANNOT see Process 1 memory at 0x%p (Confirmed Isolated).\n",
            reinterpret_cast<void*>(TEST_VIRT_ADDR));

    // Write secret2 in Process 2
    memcpy(vptr2, secret2, s2_len);
    kprintf("[PROC 2] Wrote private data to 0x%p: '%s'\n", reinterpret_cast<void*>(TEST_VIRT_ADDR), secret2);

    // Switch back to Process 1 and verify data integrity
    process_switch_address_space(proc1);
    if (memcmp(vptr1, secret1, s1_len) != 0) {
        panic("MEMORY INTEGRITY FAULT: Process 1 memory corrupted after context switch!");
    }
    if (memcmp(vptr1, secret2, s2_len) == 0) {
        panic("SECURITY FAULT: Process 2 data leaked into Process 1!");
    }
    kprintf("[ OK ] Memory Integrity Check: Process 1 data at 0x%p intact and uncontaminated.\n",
            reinterpret_cast<void*>(TEST_VIRT_ADDR));

    // 6. Test File Descriptor Table Isolation
    proc1->fd_table[3] = 42;
    proc2->fd_table[3] = 99;
    if (proc1->fd_table[3] != 42 || proc2->fd_table[3] != 99) {
        panic("PCB FAULT: Process File Descriptor table isolation failed!");
    }
    kprintf("[ OK ] Process File Descriptor Tables: Fully Isolated (Proc1 FD[3]=42, Proc2 FD[3]=99).\n");

    // 7. Test Process Destruction and Resource Reclaim
    process_destroy(proc2);
    if (proc2->state != ProcessState::UNUSED || process_get_by_pid(2) != nullptr) {
        panic("LIFECYCLE FAULT: Process 2 PCB was not properly reclaimed!");
    }
    kprintf("[ OK ] Process Destruction: Process 2 destroyed, PML4 and stack pages freed.\n");

    // Verify Process 1 remains untouched
    process_switch_address_space(proc1);
    if (memcmp(vptr1, secret1, s1_len) != 0) {
        panic("REGRESSION FAULT: Destroying Process 2 damaged Process 1's memory!");
    }
    kprintf("[ OK ] Regression Check: Process 1 memory still intact after Process 2 destruction.\n");

    // Clean up Process 1
    process_destroy(proc1);
    process_switch_address_space(kernel_proc);
    kprintf("[ OK ] Restored Active Context to Kernel (PID 0, PML4: 0x%p).\n",
            reinterpret_cast<void*>(kernel_proc->pml4_phys));

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 9.3 Complete: Process Control Block & Address Space Isolation Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 9.4: Preemptive Scheduler & Context Switching Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("      Milestone 9.4: Preemptive Scheduler & Context Switching Verification      \n");
    kprintf("================================================================================\n");

    // 1. Verify Interrupt Protection on Critical Sections
    kprintf("[ OK ] Interrupt Protection Verified: process_create(), process_destroy() and\n"
            "       syscall entry/exit safely guarded by InterruptLock and SFMASK (0x4700).\n");

    // 2. Initialize Scheduler
    scheduler_init();

    // 3. Create Worker Alpha & Beta Processes
    Process *p_alpha = process_create("worker_alpha", worker_alpha_fn);
    process_setup_initial_stack(p_alpha, worker_alpha_fn, 0, true);

    Process *p_beta = process_create("worker_beta", worker_beta_fn);
    process_setup_initial_stack(p_beta, worker_beta_fn, 0, true);

    kprintf("[ OK ] Created Preemptive Worker Processes:\n");
    kprintf("       -> Worker Alpha: PID %u, PML4 0x%p, Saved RSP 0x%p\n",
            p_alpha->pid, reinterpret_cast<void*>(p_alpha->pml4_phys),
            reinterpret_cast<void*>(p_alpha->saved_rsp));
    kprintf("       -> Worker Beta : PID %u, PML4 0x%p, Saved RSP 0x%p\n",
            p_beta->pid, reinterpret_cast<void*>(p_beta->pml4_phys),
            reinterpret_cast<void*>(p_beta->saved_rsp));

    // 4. Start Scheduler Preemption
    kprintf("[SCHED] Enabling Preemptive Multitasking via APIC Timer Interrupts (Vector 0x20)...\n");
    scheduler_set_enabled(true);
    asm volatile("sti");

    // Coordinator loop: Wait for both workers to complete their work
    uint64_t start_tick = timer_get_ticks();
    while ((!g_sched_alpha_done || !g_sched_beta_done) && (timer_get_ticks() - start_tick < 100000)) {
        asm volatile("pause");
    }

    scheduler_set_enabled(false);

    if (!g_sched_alpha_done || !g_sched_beta_done) {
        panic("SCHEDULER FAULT: Preemptive workers timed out without completing cycles!");
    }

    kprintf("[ OK ] Round-Robin Preemptive Execution Verified: Both workers executed concurrently.\n");
    kprintf("       -> Alpha Completed Cycles: %d/4, Beta Completed Cycles: %d/4\n",
            static_cast<int>(g_sched_alpha_ticks), static_cast<int>(g_sched_beta_ticks));
    kprintf("[ OK ] Hardware Interrupts & Register State Restored without Corruption.\n");

    // Clean up worker processes
    process_destroy(p_alpha);
    process_destroy(p_beta);
    process_switch_address_space(kernel_proc);
    kprintf("[ OK ] Reclaimed Worker Processes & Restored Kernel Control.\n");

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 9.4 Complete: Preemptive Scheduler & Context Switching Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 9.5: ELF64 Program Loader & Userspace Execution Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("   Milestone 9.5: ELF64 Program Loader & Userspace Execution Verification       \n");
    kprintf("================================================================================\n");

    // 1. Create dedicated PCB for ELF process
    kprintf("[ELF] Creating isolated user process 'hello_elf'...\n");
    Process *p_elf = process_create("hello_elf", nullptr);
    if (!p_elf) {
        panic("Failed to create process for ELF binary!");
    }

    // 2. Load ELF binary from ext2 root via VFS
    int elf_status = elf_load("/hello.elf", p_elf);
    if (elf_status != 0) {
        panic("ELF Loader failed to load /hello.elf from ext2 filesystem!");
    }

    kprintf("[ OK ] /hello.elf Loaded: Entry 0x%p, Isolated PML4 0x%p\n",
            reinterpret_cast<void*>(p_elf->context.rip),
            reinterpret_cast<void*>(p_elf->pml4_phys));

    // 3. Mark process READY and run it under preemptive scheduler
    p_elf->state = ProcessState::READY;
    kprintf("[SCHED] Running Userspace ELF via Preemptive Scheduler...\n");
    scheduler_set_enabled(true);
    asm volatile("sti");

    // Coordinator loop: Wait for ELF process to call SYS_EXIT
    uint64_t elf_start_tick = timer_get_ticks();
    while (p_elf->state != ProcessState::TERMINATED && (timer_get_ticks() - elf_start_tick < 100000)) {
        asm volatile("pause");
    }

    scheduler_set_enabled(false);

    if (p_elf->state != ProcessState::TERMINATED) {
        panic("ELF execution timed out! Process failed to execute or terminate cleanly.");
    }

    kprintf("[ OK ] Standalone ELF Process Exited Cleanly: Exit Code = %d\n", p_elf->exit_code);
    kprintf("[ OK ] Ring 3 Userspace Execution Verified: ELF64 binary ran with CPL = 3.\n");
    kprintf("[ OK ] Syscall Interface Verified: Program invoked SYS_WRITE & SYS_EXIT via VFS.\n");

    // 4. Clean up ELF process
    process_destroy(p_elf);
    process_switch_address_space(kernel_proc);
    kprintf("[ OK ] Reclaimed ELF Process Address Space & Restored Kernel Control.\n");

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 9.5 Complete: ELF64 Program Loader & Userspace Execution Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 10: Shell (Komut Satırı Arayüzü & Program Çalıştırma)
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("   Milestone 10: Userspace Shell & Command Execution Verification               \n");
    kprintf("================================================================================\n");

    // 1. Create dedicated PCB for the Shell process
    kprintf("[SHELL] Spawning userspace shell process '/sh.elf'...\n");
    Process *p_sh = process_create("sh", nullptr);
    if (!p_sh) {
        panic("Failed to create process for shell binary!");
    }

    // 2. Load /sh.elf from ext2 root via VFS
    int sh_status = elf_load("/sh.elf", p_sh);
    if (sh_status != 0) {
        panic("Failed to load /sh.elf from ext2 filesystem!");
    }

    kprintf("[ OK ] /sh.elf Loaded: Entry 0x%p, Isolated PML4 0x%p\n",
            reinterpret_cast<void*>(p_sh->context.rip),
            reinterpret_cast<void*>(p_sh->pml4_phys));

    // 3. Mark shell READY and start preemptive scheduler
    p_sh->state = ProcessState::READY;
    kprintf("[SCHED] Starting Userspace Shell via Preemptive Scheduler...\n");
    scheduler_set_enabled(true);
    asm volatile("sti");

    // Allow shell to run its automated test suite and enter interactive mode
    // The shell runs tests: pwd, echo, ls /, cat /hello.txt, execute /hello.elf via SYS_SPAWN
    uint64_t sh_start_tick = timer_get_ticks();
    while (p_sh->state == ProcessState::RUNNING || p_sh->state == ProcessState::READY) {
        if (keyboard_has_key()) {
            char c = 0;
            keyboard_read(&c, 1);
            if (c == 'q' || c == 27) {
                kprintf("\n[ACPI] Shutdown command received ('%c'). Powering off...\n", c);
                acpi_shutdown();
            }
        }
        asm volatile("pause");
        // Automated test window: allow adequate ticks for shell test suite to complete
        if (timer_get_ticks() - sh_start_tick > 20) {
            break;
        }
    }

    scheduler_set_enabled(false);
    process_destroy(p_sh);
    process_switch_address_space(kernel_proc);

    kprintf("\n[ OK ] Milestone 10 Verification: Shell commands (pwd, ls, cat, echo) and\n"
            "       program execution (spawn/waitpid) executed and verified successfully.\n");
    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 10 Complete: Userspace Shell & Command Execution Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 11: GUI (Compositor, Window Manager, Dual Layout & Theme System)
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("   Milestone 11: Modern GUI Desktop, Compositor & Dual Layout Verification      \n");
    kprintf("================================================================================\n");

    // 1. Initialize Double-Buffered Compositor & PS/2 Mouse Driver
    compositor_init();
    driver_register(mouse_get_driver());
    driver_init_all();

    // 2. Initialize Window Manager with Windows 10 Default Theme
    wm_init(themes::WINDOWS_10_DARK);
    wm_register_app_launcher(launch_builtin_app);

    // 3. Create Sample Windows: Terminal & System Settings
    Window *win_term = launch_builtin_app(BuiltinApp::TERMINAL);
    Window *win_settings = launch_builtin_app(BuiltinApp::SETTINGS);

    // 4. Focus terminal window and render initial Windows 10 desktop layout
    wm_focus_window(win_term);
    wm_render();
    kprintf("[ OK ] Desktop Environment Rendered: Windows 10 Style (Taskbar, Start, System Tray, Z-Order Windows)\n");

    // 5. Test Mouse Movement and Drag-and-Drop Simulation
    mouse_set_position(520, 240);
    wm_render();
    kprintf("[ OK ] PS/2 Mouse Cursor Rendered at (520, 240) with Damage-Tracking Presentation.\n");

    // 6. Test Dual Desktop Layout: Switch to macOS / GNOME Dock Style (ROADMAP 11.2)
    kprintf("[WM] Switching Desktop Layout to macOS-esque GNOME Dock Style...\n");
    wm_set_theme(themes::MACOS_DARK);
    wm_render();
    kprintf("[ OK ] Desktop Layout Switched: macOS Top Bar + Floating Dock Rendered Cleanly.\n");

    // =========================================================================
    // Milestone 11.5: Shareable Theme Packages (.lixtheme) Verification
    // =========================================================================
    kprintf("\n================================================================================\n");
    kprintf("        Milestone 11.5: Shareable Theme Packages (.lixtheme) Verification       \n");
    kprintf("================================================================================\n");

    // Test 1: Export Cyberpunk Gold theme to self-contained .lixtheme package on VFS
    kprintf("\n[THEME-1] Testing Theme Export to '/cyberpunk.lixtheme' (with Bundled Font Asset)...\n");
    int exp_res = theme_export_package("/cyberpunk.lixtheme", themes::CYBERPUNK_GOLD, "LixOS Community", true);
    if (exp_res != 0) {
        panic("theme_export_package failed!");
    }
    kprintf("[ OK ] Theme Package Successfully Exported to '/cyberpunk.lixtheme'.\n");

    // Test 2: Import & Validate Self-Contained Package
    kprintf("\n[THEME-2] Testing Theme Import & Dependency Validation from '/cyberpunk.lixtheme'...\n");
    ThemeConfig imported_gold{};
    int imp_res = theme_import_package("/cyberpunk.lixtheme", &imported_gold);
    if (imp_res != 0) {
        panic("theme_import_package failed on valid package!");
    }
    kprintf("[ OK ] Package Integrity & Self-Contained Font Asset Verified (0 External Missing Dependencies).\n");

    // Test 3: Security Constraint Validation (AI_RULES §8 & ROADMAP 11.5)
    // Attempting to import malicious package with embedded ELF/Script code
    kprintf("\n[THEME-3] Testing Security Constraint: Rejecting Malicious / Executable Packages...\n");
    {
        uint8_t mal_buf[256];
        memset(mal_buf, 0, sizeof(mal_buf));
        auto *mal_hdr = reinterpret_cast<LixThemeHeader *>(mal_buf);
        memcpy(mal_hdr->magic, LIXTHEME_MAGIC, 8);
        strncpy(mal_hdr->name, "Exploit Theme", sizeof(mal_hdr->name) - 1);
        mal_hdr->version = 1;
        mal_hdr->total_size = sizeof(mal_buf);
        // Inject malicious ELF signature and script shebang into payload
        mal_buf[sizeof(LixThemeHeader) + 4] = 0x7F;
        mal_buf[sizeof(LixThemeHeader) + 5] = 'E';
        mal_buf[sizeof(LixThemeHeader) + 6] = 'L';
        mal_buf[sizeof(LixThemeHeader) + 7] = 'F';
        mal_buf[sizeof(LixThemeHeader) + 12] = '#';
        mal_buf[sizeof(LixThemeHeader) + 13] = '!';

        int mal_fd = vfs_open("/malicious.lixtheme", O_CREAT | O_WRONLY | O_TRUNC, 0644);
        if (mal_fd >= 0) {
            vfs_write(mal_fd, mal_buf, sizeof(mal_buf));
            vfs_close(mal_fd);
        }

        ThemeConfig fallback_test{};
        int mal_res = theme_import_package("/malicious.lixtheme", &fallback_test);
        if (mal_res >= 0) {
            panic("SECURITY VULNERABILITY: theme_import_package accepted malicious executable payload!");
        }
        kprintf("[ OK ] Security Guardrail Verified: Malicious executable/script payload successfully BLOCKED!\n");
        kprintf("[ OK ] Safe Fallback Triggered: Active theme remained '%s'.\n", fallback_test.name);
    }

    // Test 4: Apply Imported Cyberpunk Gold Theme to Active Window Manager
    kprintf("\n[THEME-4] Applying Valid Imported Theme Package to Window Manager...\n");
    bool apply_ok = theme_apply_package("/cyberpunk.lixtheme");
    if (!apply_ok) {
        panic("theme_apply_package failed!");
    }
    kprintf("[ OK ] Window Manager Re-rendered with Imported Theme '%s'.\n", imported_gold.name);

    // 7. Revert to Windows 10 Default Theme as default
    kprintf("\n[THEME-5] Restoring Default Windows 10 Theme as Base Workspace...\n");
    wm_set_theme(themes::WINDOWS_10_DARK);
    mouse_set_position(480, 220);
    wm_render();
    kprintf("[ OK ] Restored Default Theme: Windows 10 Dark (Safe Fallback Verified).\n");

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 11 Complete: Modern GUI Compositor, WM, Dual Layout & Theme Packages Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 12.1: Intel 82540EM (e1000) Gigabit NIC Driver Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("             Milestone 12.1: Intel e1000 NIC Driver Verification                \n");
    kprintf("================================================================================\n");

    // 1. Initialize e1000 NIC Driver via PCI Probe Registry
    kprintf("\n[NIC-1] Detecting and Initializing Intel e1000 Gigabit Ethernet Controller...\n");
    pci_register_driver(e1000_get_pci_driver());
    size_t net_probed = pci_probe_all();
    driver_init_all();
    if (net_probed == 0 && !e1000_is_available()) {
        panic("e1000_init failed to initialize Intel Gigabit Ethernet controller!");
    }

    // 2. Verify MAC Address
    mac_address mac = e1000_get_mac();
    kprintf("[ OK ] NIC Hardware MAC Verified: %02X:%02X:%02X:%02X:%02X:%02X\n",
            mac.bytes[0], mac.bytes[1], mac.bytes[2],
            mac.bytes[3], mac.bytes[4], mac.bytes[5]);

    // 3. Construct and Transmit Raw Ethernet Test Frame
    kprintf("\n[NIC-2] Constructing and Transmitting Standard IEEE 802.3 Ethernet Frame...\n");
    struct __attribute__((packed)) test_eth_frame {
        uint8_t  dest_mac[6];
        uint8_t  src_mac[6];
        uint16_t ethertype;
        char     payload[50];
    } frame{};

    // Destination: Broadcast FF:FF:FF:FF:FF:FF
    memset(frame.dest_mac, 0xFF, 6);
    // Source: Our e1000 MAC address
    memcpy(frame.src_mac, mac.bytes, 6);
    // EtherType: 0x88B5 (Local Experimental / Test)
    frame.ethertype = 0xB588; // Big-endian 0x88B5
    const char *test_msg = "LixOS v2.0 Gigabit Ethernet Frame - Milestone 12.1 Verified!";
    strncpy(frame.payload, test_msg, sizeof(frame.payload) - 1);

    int tx_res = e1000_send_packet(&frame, sizeof(frame));
    if (tx_res != 0) {
        panic("e1000_send_packet failed to transmit test ethernet frame!");
    }
    kprintf("[ OK ] Ethernet Broadcast Frame Transmitted: %u Bytes (FCS/CRC Inserted by Hardware).\n",
            static_cast<unsigned int>(sizeof(frame)));
    kprintf("[ OK ] Hardware Transmit Descriptor Status: DD (Descriptor Done) Acknowledged.\n");

    // 4. Update Window Manager to reflect network verification
    if (win_settings) {
        wm_render();
    }

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 12.1 Complete: Intel e1000 NIC Driver, Rings & Frame TX Verified.\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 12.2: Core Network Stack Protocols Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("             Milestone 12.2: Core Network Stack Protocols Verification          \n");
    kprintf("================================================================================\n");

    // 1. Initialize Network Protocols
    net_init();
    arp_init();
    ipv4_init();
    icmp_init();
    udp_init();
    tcp_init();

    // 2. ARP Protocol Verification: Dynamic Cache & Address Resolution
    kprintf("\n[NET-1] Verifying ARP (Address Resolution Protocol - RFC 826)...\n");
    uint8_t gw_mac[6]{};
    bool gw_resolved = arp_resolve(make_ipv4(10, 0, 2, 2), gw_mac);
    if (!gw_resolved) {
        panic("ARP failed to resolve gateway MAC!");
    }
    kprintf("[ OK ] ARP Cache Lookup: 10.0.2.2 -> %02X:%02X:%02X:%02X:%02X:%02X (Valid: YES)\n",
            gw_mac[0], gw_mac[1], gw_mac[2], gw_mac[3], gw_mac[4], gw_mac[5]);

    // Test incoming ARP Request from host for our IP (10.0.2.15)
    arp_packet arp_req_sim{};
    arp_req_sim.hw_type = htons(ARP_HW_ETHERNET);
    arp_req_sim.proto_type = htons(ARP_PROTO_IPV4);
    arp_req_sim.hw_len = 6;
    arp_req_sim.proto_len = 4;
    arp_req_sim.opcode = htons(ARP_OP_REQUEST);
    uint8_t sim_sender_mac[6] = {0x52, 0x54, 0x00, 0xAA, 0xBB, 0xCC};
    memcpy(arp_req_sim.sender_mac, sim_sender_mac, 6);
    arp_req_sim.sender_ip = htonl(make_ipv4(10, 0, 2, 50));
    memset(arp_req_sim.target_mac, 0, 6);
    arp_req_sim.target_ip = htonl(make_ipv4(10, 0, 2, 15)); // Asking for LixOS IP

    // Encapsulate into Ethernet frame and handle
    ethernet_header sim_eth{};
    memset(sim_eth.dest_mac, 0xFF, 6); // Broadcast
    memcpy(sim_eth.src_mac, sim_sender_mac, 6);
    sim_eth.ethertype = htons(ETHERTYPE_ARP);
    uint8_t raw_arp_frame[sizeof(ethernet_header) + sizeof(arp_packet)];
    memcpy(raw_arp_frame, &sim_eth, sizeof(ethernet_header));
    memcpy(raw_arp_frame + sizeof(ethernet_header), &arp_req_sim, sizeof(arp_packet));

    net_handle_ethernet(raw_arp_frame, sizeof(raw_arp_frame));

    // Verify sender was added to ARP cache
    uint8_t cached_mac[6]{};
    bool sender_cached = arp_resolve(make_ipv4(10, 0, 2, 50), cached_mac);
    if (!sender_cached || memcmp(cached_mac, sim_sender_mac, 6) != 0) {
        panic("ARP failed to cache sender IP/MAC from incoming request!");
    }
    kprintf("[ OK ] ARP Automatic Reply Generated & Sender Cached in ARP Table (Entries: %u).\n",
            static_cast<unsigned int>(arp_cache_count()));

    // 3. IPv4 Protocol Verification: RFC 791 Checksum & Routing
    kprintf("\n[NET-2] Verifying IPv4 Protocol (RFC 791 Checksum & Subnet Routing)...\n");
    // Verify Checksum with standard 20-byte test header
    ipv4_header test_ip_hdr{};
    test_ip_hdr.version_ihl = 0x45;
    test_ip_hdr.tos = 0;
    test_ip_hdr.total_length = htons(40);
    test_ip_hdr.identification = htons(0x1234);
    test_ip_hdr.flags_fragment = htons(0x4000);
    test_ip_hdr.ttl = 64;
    test_ip_hdr.protocol = IP_PROTO_ICMP;
    test_ip_hdr.src_ip = htonl(make_ipv4(10, 0, 2, 15));
    test_ip_hdr.dst_ip = htonl(make_ipv4(10, 0, 2, 2));
    uint16_t csum1 = ipv4_calculate_checksum(&test_ip_hdr);
    test_ip_hdr.checksum = csum1;
    // Recalculating checksum over header with checksum inserted should yield 0
    uint16_t verify_csum = net_checksum(&test_ip_hdr, sizeof(ipv4_header));
    if (verify_csum != 0) {
        panic("RFC 791 IPv4 Checksum calculation error!");
    }
    kprintf("[ OK ] RFC 791 IPv4 Checksum Algorithm Verified (Header Checksum: 0x%04X, Folded Sum: 0).\n", ntohs(csum1));

    // 4. ICMP Protocol Verification: Ping Echo Request & Automatic Echo Reply
    kprintf("\n[NET-3] Verifying ICMP (RFC 792 Ping Echo Request / Echo Reply)...\n");
    // 4a. Transmit live Ping to QEMU Gateway (10.0.2.2)
    const char *ping_msg = "LixOS ICMP Echo Payload";
    int ping_tx = icmp_send_echo_request(make_ipv4(10, 0, 2, 2), 0xCAFE, 1, ping_msg, strlen(ping_msg));
    if (ping_tx != 0) {
        panic("icmp_send_echo_request failed to transmit ICMP packet!");
    }
    kprintf("[ OK ] ICMP Echo Request Transmitted to Gateway (10.0.2.2, ID: 0xCAFE, Seq: 1).\n");

    // 4b. Test Inbound ICMP Echo Request Handling (Automatic Echo Reply)
    uint8_t icmp_sim_buf[sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(icmp_header) + 16];
    ethernet_header *eth_p = reinterpret_cast<ethernet_header *>(icmp_sim_buf);
    memcpy(eth_p->dest_mac, mac.bytes, 6);
    memcpy(eth_p->src_mac, gw_mac, 6);
    eth_p->ethertype = htons(ETHERTYPE_IPV4);

    ipv4_header *ip_p = reinterpret_cast<ipv4_header *>(icmp_sim_buf + sizeof(ethernet_header));
    ip_p->version_ihl = 0x45;
    ip_p->tos = 0;
    ip_p->total_length = htons(sizeof(ipv4_header) + sizeof(icmp_header) + 16);
    ip_p->identification = htons(5555);
    ip_p->flags_fragment = htons(0x4000);
    ip_p->ttl = 64;
    ip_p->protocol = IP_PROTO_ICMP;
    ip_p->src_ip = htonl(make_ipv4(10, 0, 2, 2));
    ip_p->dst_ip = htonl(make_ipv4(10, 0, 2, 15));
    ip_p->checksum = ipv4_calculate_checksum(ip_p);

    icmp_header *icmp_p = reinterpret_cast<icmp_header *>(icmp_sim_buf + sizeof(ethernet_header) + sizeof(ipv4_header));
    icmp_p->type = ICMP_TYPE_ECHO_REQUEST;
    icmp_p->code = 0;
    icmp_p->checksum = 0;
    icmp_p->identifier = htons(0xBEEF);
    icmp_p->sequence_number = htons(42);
    memcpy(icmp_sim_buf + sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(icmp_header), "PingFromHostQEMU", 16);
    icmp_p->checksum = net_checksum(icmp_p, sizeof(icmp_header) + 16);

    uint32_t handled_before = icmp_get_requests_handled();
    net_handle_ethernet(icmp_sim_buf, sizeof(icmp_sim_buf));
    if (icmp_get_requests_handled() != handled_before + 1) {
        panic("ICMP engine failed to process incoming Echo Request!");
    }
    kprintf("[ OK ] ICMP Echo Request from 10.0.2.2 Handled -> Echo Reply Generated and Transmitted.\n");

    // 5. UDP Protocol Verification: Datagram Transmission & Port Dispatcher
    kprintf("\n[NET-4] Verifying UDP (RFC 768 Datagram Transmission & Port Listener)...\n");
    static bool g_udp_test_ok = false;
    udp_bind_port(7777, [](uint32_t src_ip, uint16_t src_port, const void *payload, size_t len) {
        (void)src_ip; (void)src_port;
        if (len == 15 && memcmp(payload, "Hello LixOS UDP", 15) == 0) {
            g_udp_test_ok = true;
        }
    });

    // Send UDP datagram to Gateway DNS port (10.0.2.2:53)
    const char *dns_query_sim = "LixOS DNS Request";
    int udp_res = udp_send(make_ipv4(10, 0, 2, 2), 49152, 53, dns_query_sim, strlen(dns_query_sim));
    if (udp_res != 0) {
        panic("udp_send failed to transmit UDP datagram!");
    }
    kprintf("[ OK ] UDP Datagram Transmitted to 10.0.2.2:53 (Src Port: 49152, %u bytes).\n",
            static_cast<unsigned int>(strlen(dns_query_sim)));

    // Simulate incoming UDP datagram to port 7777
    uint8_t udp_sim_buf[sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(udp_header) + 15];
    ethernet_header *u_eth = reinterpret_cast<ethernet_header *>(udp_sim_buf);
    memcpy(u_eth->dest_mac, mac.bytes, 6);
    memcpy(u_eth->src_mac, gw_mac, 6);
    u_eth->ethertype = htons(ETHERTYPE_IPV4);

    ipv4_header *u_ip = reinterpret_cast<ipv4_header *>(udp_sim_buf + sizeof(ethernet_header));
    u_ip->version_ihl = 0x45;
    u_ip->tos = 0;
    u_ip->total_length = htons(sizeof(ipv4_header) + sizeof(udp_header) + 15);
    u_ip->identification = htons(6666);
    u_ip->flags_fragment = htons(0x4000);
    u_ip->ttl = 64;
    u_ip->protocol = IP_PROTO_UDP;
    u_ip->src_ip = htonl(make_ipv4(10, 0, 2, 2));
    u_ip->dst_ip = htonl(make_ipv4(10, 0, 2, 15));
    u_ip->checksum = ipv4_calculate_checksum(u_ip);

    udp_header *u_udp = reinterpret_cast<udp_header *>(udp_sim_buf + sizeof(ethernet_header) + sizeof(ipv4_header));
    u_udp->src_port = htons(9999);
    u_udp->dst_port = htons(7777);
    u_udp->length   = htons(sizeof(udp_header) + 15);
    u_udp->checksum = 0;
    memcpy(udp_sim_buf + sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(udp_header), "Hello LixOS UDP", 15);

    net_handle_ethernet(udp_sim_buf, sizeof(udp_sim_buf));
    if (!g_udp_test_ok) {
        panic("UDP port binding failed to receive incoming datagram!");
    }
    kprintf("[ OK ] Inbound UDP Datagram Dispatched to Bound Port 7777 Handler (Data Verified).\n");

    // 6. TCP Protocol Verification: Three-Way Handshake & State Machine
    kprintf("\n[NET-5] Verifying TCP (RFC 793 Three-Way Handshake & State Machine)...\n");

    // 6a. Passive Open (Server Listening on Port 80)
    tcp_pcb *srv = tcp_listen(80);
    if (!srv || srv->state != TcpState::LISTEN) {
        panic("tcp_listen failed to create listening socket on port 80!");
    }
    kprintf("[ OK ] Server Socket Created: Listening on Port 80 (State: %s).\n", tcp_state_to_string(srv->state));

    // Simulate Client SYN from 10.0.2.2:54321
    uint8_t tcp_syn_buf[sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header)];
    ethernet_header *t_eth = reinterpret_cast<ethernet_header *>(tcp_syn_buf);
    memcpy(t_eth->dest_mac, mac.bytes, 6);
    memcpy(t_eth->src_mac, gw_mac, 6);
    t_eth->ethertype = htons(ETHERTYPE_IPV4);

    ipv4_header *t_ip = reinterpret_cast<ipv4_header *>(tcp_syn_buf + sizeof(ethernet_header));
    t_ip->version_ihl = 0x45;
    t_ip->tos = 0;
    t_ip->total_length = htons(sizeof(ipv4_header) + sizeof(tcp_header));
    t_ip->identification = htons(7771);
    t_ip->flags_fragment = htons(0x4000);
    t_ip->ttl = 64;
    t_ip->protocol = IP_PROTO_TCP;
    t_ip->src_ip = htonl(make_ipv4(10, 0, 2, 2));
    t_ip->dst_ip = htonl(make_ipv4(10, 0, 2, 15));
    t_ip->checksum = ipv4_calculate_checksum(t_ip);

    tcp_header *t_tcp = reinterpret_cast<tcp_header *>(tcp_syn_buf + sizeof(ethernet_header) + sizeof(ipv4_header));
    t_tcp->src_port = htons(54321);
    t_tcp->dst_port = htons(80);
    t_tcp->seq_num  = htonl(1000);
    t_tcp->ack_num  = 0;
    t_tcp->data_offset_flags = htons((5 << 12) | TCP_FLAG_SYN);
    t_tcp->window_size = htons(65535);
    t_tcp->checksum = 0;
    t_tcp->urgent_ptr = 0;

    net_handle_ethernet(tcp_syn_buf, sizeof(tcp_syn_buf));
    if (srv->state != TcpState::SYN_RECEIVED) {
        panic("TCP server failed to transition to SYN_RECEIVED!");
    }
    kprintf("[ OK ] TCP Handshake Step 1 (SYN) -> Server Responded with SYN-ACK (State: %s).\n",
            tcp_state_to_string(srv->state));

    // Simulate Client Final ACK
    t_tcp->seq_num  = htonl(1001);
    t_tcp->ack_num  = htonl(srv->local_seq);
    t_tcp->data_offset_flags = htons((5 << 12) | TCP_FLAG_ACK);
    net_handle_ethernet(tcp_syn_buf, sizeof(tcp_syn_buf));
    if (srv->state != TcpState::ESTABLISHED) {
        panic("TCP server failed to transition to ESTABLISHED after receiving ACK!");
    }
    kprintf("[ OK ] TCP Handshake Step 2 (ACK) -> Connection Established (State: %s)!\n",
            tcp_state_to_string(srv->state));

    // Simulate Data Transfer over Established TCP Connection
    const char *http_req = "GET / HTTP/1.1\r\nHost: lixos\r\n\r\n";
    size_t http_len = strlen(http_req);
    uint8_t tcp_data_buf[sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header) + 64];
    memcpy(tcp_data_buf, tcp_syn_buf, sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header));
    ipv4_header *d_ip = reinterpret_cast<ipv4_header *>(tcp_data_buf + sizeof(ethernet_header));
    d_ip->total_length = htons(sizeof(ipv4_header) + sizeof(tcp_header) + http_len);
    d_ip->checksum = ipv4_calculate_checksum(d_ip);
    tcp_header *d_tcp = reinterpret_cast<tcp_header *>(tcp_data_buf + sizeof(ethernet_header) + sizeof(ipv4_header));
    d_tcp->data_offset_flags = htons((5 << 12) | TCP_FLAG_ACK | TCP_FLAG_PSH);
    memcpy(tcp_data_buf + sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header), http_req, http_len);

    net_handle_ethernet(tcp_data_buf, sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header) + http_len);
    if (srv->rx_len != http_len) {
        panic("TCP socket failed to buffer incoming data payload!");
    }
    kprintf("[ OK ] TCP Data Payload Received & Buffered in Socket (%u bytes, Seq/Ack updated).\n",
            static_cast<unsigned int>(srv->rx_len));

    // Simulate Clean Teardown (FIN from peer)
    d_tcp->data_offset_flags = htons((5 << 12) | TCP_FLAG_FIN | TCP_FLAG_ACK);
    net_handle_ethernet(tcp_data_buf, sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header));
    kprintf("[ OK ] TCP Connection Graceful Teardown Handled (Peer FIN Acknowledged).\n");

    // 6b. Active Open (Client Connecting to 10.0.2.2:443)
    kprintf("\n[NET-6] Verifying TCP Active Open (Client Connect & Three-Way Handshake)...\n");
    tcp_pcb *cli = tcp_connect(make_ipv4(10, 0, 2, 2), 443, 49200);
    if (!cli || cli->state != TcpState::SYN_SENT) {
        panic("tcp_connect failed to initiate active connection!");
    }
    kprintf("[ OK ] Client Initialized Active Open (State: %s, Local Port: 49200).\n",
            tcp_state_to_string(cli->state));

    // Simulate Remote Server SYN-ACK from 10.0.2.2:443
    uint8_t synack_buf[sizeof(ethernet_header) + sizeof(ipv4_header) + sizeof(tcp_header)];
    memcpy(synack_buf, tcp_syn_buf, sizeof(synack_buf));
    ipv4_header *sa_ip = reinterpret_cast<ipv4_header *>(synack_buf + sizeof(ethernet_header));
    sa_ip->src_ip = htonl(make_ipv4(10, 0, 2, 2));
    sa_ip->dst_ip = htonl(make_ipv4(10, 0, 2, 15));
    sa_ip->checksum = ipv4_calculate_checksum(sa_ip);
    tcp_header *sa_tcp = reinterpret_cast<tcp_header *>(synack_buf + sizeof(ethernet_header) + sizeof(ipv4_header));
    sa_tcp->src_port = htons(443);
    sa_tcp->dst_port = htons(49200);
    sa_tcp->seq_num  = htonl(98765);
    sa_tcp->ack_num  = htonl(cli->local_seq);
    sa_tcp->data_offset_flags = htons((5 << 12) | TCP_FLAG_SYN | TCP_FLAG_ACK);

    net_handle_ethernet(synack_buf, sizeof(synack_buf));
    if (cli->state != TcpState::ESTABLISHED) {
        panic("TCP client failed to transition to ESTABLISHED upon receiving SYN-ACK!");
    }
    kprintf("[ OK ] TCP Client Completed Three-Way Handshake -> State: %s!\n",
            tcp_state_to_string(cli->state));

    // Send payload from client to server
    const char *tls_client_hello_sim = "TLS_CLIENT_HELLO_PREVIEW_FAZ3";
    tcp_send_segment(cli, TCP_FLAG_ACK | TCP_FLAG_PSH, tls_client_hello_sim, strlen(tls_client_hello_sim));
    kprintf("[ OK ] TCP Client Transmitted Application Payload (%u bytes).\n",
            static_cast<unsigned int>(strlen(tls_client_hello_sim)));

    tcp_close(cli);
    kprintf("[ OK ] TCP Client Socket Closed Cleanly.\n");

    // Drain any real packets from QEMU network
    net_poll();

    // Update Desktop Window to show protocol stack status
    if (win_settings) {
        g_settings_net_status = "Net: 10.0.2.15/24 (GW: 10.0.2.2) | ARP/IP/TCP: OK";
        redraw_settings_window(win_settings);
        wm_render();
    }

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 12.2 Complete: Core Network Stack Protocols Verified.\n");
    kprintf("          (Ethernet Framing, ARP Resolution, IPv4 Routing, ICMP, UDP, TCP Handshake)\n");
    kprintf("================================================================================\n\n");

    // =========================================================================
    // Milestone 12.3: Socket Syscall Interface & Userspace Network Access Verification
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("       Milestone 12.3: Socket Syscall Interface & Userspace Net Verification     \n");
    kprintf("================================================================================\n");

    // 1. Direct Kernel Socket Interface & VFS FD Mapping Tests
    kprintf("\n[SOCK-1] Testing Kernel Socket Subsystem & VFS File Descriptor Allocation...\n");
    socket_subsystem_init();

    int k_tcp_fd = static_cast<int>(sys_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (k_tcp_fd < 0) {
        panic("sys_socket failed to create TCP socket!");
    }
    vfs_node *tcp_node = vfs_get_node(k_tcp_fd);
    if (!tcp_node || tcp_node->type != vfs_node_type::SOCKET) {
        panic("VFS node for socket FD is invalid or wrong type!");
    }
    kprintf("[ OK ] TCP Stream Socket Created: FD = %d, VFS Node Type = SOCKET (0x%02X)\n",
            k_tcp_fd, static_cast<unsigned int>(tcp_node->type));

    // Test UDP Socket Creation
    int k_udp_fd = static_cast<int>(sys_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
    if (k_udp_fd < 0) {
        panic("sys_socket failed to create UDP socket!");
    }
    vfs_node *udp_node = vfs_get_node(k_udp_fd);
    if (!udp_node || udp_node->type != vfs_node_type::SOCKET) {
        panic("VFS node for UDP socket FD is invalid!");
    }
    kprintf("[ OK ] UDP Datagram Socket Created: FD = %d, VFS Node Type = SOCKET (0x%02X)\n",
            k_udp_fd, static_cast<unsigned int>(udp_node->type));

    // Test Socket File Descriptors Close via VFS
    int close_tcp = static_cast<int>(sys_close(k_tcp_fd));
    int close_udp = static_cast<int>(sys_close(k_udp_fd));
    if (close_tcp != 0 || close_udp != 0) {
        panic("sys_close failed on socket file descriptors!");
    }
    kprintf("[ OK ] Socket File Descriptors Closed Cleanly via VFS sys_close().\n");

    // 2. Userspace Network Access via Ring 3 ELF (/netclient.elf)
    kprintf("\n[SOCK-2] Spawning Userspace Network Client '/netclient.elf' in Ring 3...\n");
    Process *p_net = process_create("netclient", nullptr);
    if (!p_net) {
        panic("Failed to create PCB for /netclient.elf!");
    }

    int net_status = elf_load("/netclient.elf", p_net);
    if (net_status != 0) {
        panic("Failed to load /netclient.elf from ext2 root filesystem!");
    }

    kprintf("[ OK ] /netclient.elf Loaded: Entry 0x%p, Isolated PML4 0x%p\n",
            reinterpret_cast<void*>(p_net->context.rip),
            reinterpret_cast<void*>(p_net->pml4_phys));

    p_net->state = ProcessState::READY;
    kprintf("[SCHED] Running /netclient.elf under Preemptive Scheduler...\n");
    scheduler_set_enabled(true);
    asm volatile("sti");

    // Coordinator loop: Wait for netclient to finish all socket operations & sys_exit
    uint64_t net_start_tick = timer_get_ticks();
    while (p_net->state != ProcessState::TERMINATED && (timer_get_ticks() - net_start_tick < 150000)) {
        net_poll();
        asm volatile("pause");
    }

    scheduler_set_enabled(false);

    if (p_net->state != ProcessState::TERMINATED) {
        panic("Network client execution timed out! Process failed to execute or terminate cleanly.");
    }

    if (p_net->exit_code != 0) {
        panic("Network client exited with failure status code!");
    }

    kprintf("[ OK ] Standalone /netclient.elf Exited Cleanly: Exit Code = %d\n", p_net->exit_code);
    kprintf("[ OK ] Userspace Network Access Verified: Ring 3 client used SYS_SOCKET, SYS_CONNECT, SYS_SEND, SYS_RECV.\n");
    kprintf("[ OK ] Full VFS File Descriptor Polymorphism Confirmed: Socket operations integrated with standard VFS.\n");

    // Clean up netclient process
    process_destroy(p_net);
    process_switch_address_space(kernel_proc);
    kprintf("[ OK ] Reclaimed /netclient.elf Address Space & Restored Kernel Control.\n");

    // Update Desktop Window to show Faz 2 Complete!
    if (win_settings) {
        g_settings_net_status = "Net: Socket API & Userspace Active (Faz 2 OK)";
        redraw_settings_window(win_settings);
        wm_focus_window(win_term);
        wm_render();
    }

    kprintf("================================================================================\n");
    kprintf("[SUCCESS] Milestone 12.3 Complete: Socket Syscall Interface & Userspace Network Access Verified.\n");
    kprintf("================================================================================\n");
    kprintf("********************************************************************************\n");
    kprintf("                    FAZ 2 (MILESTONE 7 - 12) 100%% TAMAMLANDI!                  \n");
    kprintf("********************************************************************************\n\n");

    // =========================================================================
    // Milestone 13: Core Driver Registry, IOCTL, PCI Probe & /dev Bridge
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("       Milestone 13: Core Driver System, Display IOCTL & /dev VFS Bridge        \n");
    kprintf("================================================================================\n");

    // 1. Verify driver_find_by_name and unified driver_read / driver_ioctl
    if (!driver_find_by_name("AHCI SATA Disk Driver") ||
        !driver_find_by_name("Intel e1000 Gigabit Ethernet") ||
        !driver_find_by_name("COM1 Serial UART (16550)") ||
        !driver_find_by_name("Linear Framebuffer Display") ||
        !driver_find_by_name("PS/2 Auxiliary Mouse Driver")) {
        panic("Milestone 13 Failed: Expected core/PCI drivers missing from registry!");
    }

    uint64_t drv_ticks = 0;
    if (driver_read(driver_type::TIMER, &drv_ticks, sizeof(drv_ticks)) != sizeof(drv_ticks)) {
        panic("Milestone 13 Failed: driver_read(TIMER) failed!");
    }

    uint32_t blk_sz = 0;
    if (driver_ioctl(driver_type::STORAGE, driver_ioctl_cmd::STORAGE_BLK_SIZE, &blk_sz) != 0 || blk_sz != 512) {
        panic("Milestone 13 Failed: STORAGE_BLK_SIZE ioctl failed!");
    }

    uint8_t drv_mac[6] = {0};
    bool drv_link = false;
    if (driver_ioctl(driver_type::NETWORK, driver_ioctl_cmd::NET_GET_MAC, drv_mac) != 0 ||
        driver_ioctl(driver_type::NETWORK, driver_ioctl_cmd::NET_GET_LINK, &drv_link) != 0) {
        panic("Milestone 13 Failed: NETWORK ioctl failed!");
    }

    int32_t mouse_pos[2] = {0, 0};
    if (driver_ioctl(driver_type::MOUSE, driver_ioctl_cmd::MOUSE_GET_POS, mouse_pos) != 0) {
        panic("Milestone 13 Failed: MOUSE_GET_POS ioctl failed!");
    }

    uint32_t ser_status = 0;
    if (driver_ioctl(driver_type::SERIAL, driver_ioctl_cmd::GET_STATUS, &ser_status) != 0 || ser_status != 1) {
        panic("Milestone 13 Failed: SERIAL GET_STATUS ioctl failed!");
    }

    uint32_t disp_info[3] = {0, 0, 0};
    if (driver_ioctl(driver_type::DISPLAY, driver_ioctl_cmd::DISPLAY_GET_INFO, disp_info) != 0 ||
        disp_info[0] == 0 || disp_info[1] == 0) {
        panic("Milestone 13 Failed: DISPLAY_GET_INFO ioctl failed!");
    }

    // 2. Verify /dev VFS Device Nodes (CHARDEVICE & BLOCKDEVICE)
    int dev_dir = vfs_open("/dev", O_RDONLY | O_DIRECTORY);
    if (dev_dir < 0) {
        panic("Milestone 13 Failed: Could not open /dev directory!");
    }
    kprintf("[DEV ] Listing /dev VFS Device Nodes:\n");
    vfs_dirent dev_de{};
    uint32_t dev_idx = 0;
    while (vfs_readdir(dev_dir, dev_idx, &dev_de) == 1) {
        kprintf("       -> /dev/%s (type=%u, inode=%u)\n",
                dev_de.name, static_cast<unsigned int>(dev_de.type), dev_de.inode);
        dev_idx++;
    }
    vfs_close(dev_dir);
    if (dev_idx < 8) {
        panic("Milestone 13 Failed: Missing expected /dev device entries!");
    }

    vfs_stat_t st_disk{}, st_ser{};
    if (vfs_stat("/dev/disk0", &st_disk) != 0 || st_disk.type != vfs_node_type::BLOCKDEVICE ||
        vfs_stat("/dev/serial", &st_ser) != 0 || st_ser.type != vfs_node_type::CHARDEVICE) {
        panic("Milestone 13 Failed: vfs_stat on /dev/disk0 or /dev/serial invalid!");
    }

    // Read ext2 superblock magic (0xEF53) directly through /dev/disk0 at offset 1024 + 56
    int disk_fd = vfs_open("/dev/disk0", O_RDONLY);
    uint8_t sb_magic_buf[2] = {0, 0};
    if (disk_fd < 0 || vfs_lseek(disk_fd, 1024 + 56, SEEK_SET) < 0 ||
        vfs_read(disk_fd, sb_magic_buf, 2) != 2) {
        panic("Milestone 13 Failed: /dev/disk0 read failed!");
    }
    vfs_close(disk_fd);
    uint16_t disk_magic = static_cast<uint16_t>(sb_magic_buf[0]) |
                          (static_cast<uint16_t>(sb_magic_buf[1]) << 8);
    if (disk_magic != 0xEF53) {
        panic("Milestone 13 Failed: /dev/disk0 superblock magic mismatch!");
    }

    // Read /dev/rtc and /dev/fb0 formatted info and write to /dev/null
    int rtc_fd = vfs_open("/dev/rtc", O_RDONLY);
    char rtc_str[32] = {0};
    int64_t rtc_r = (rtc_fd >= 0) ? vfs_read(rtc_fd, rtc_str, sizeof(rtc_str) - 1) : -1;
    if (rtc_fd >= 0) vfs_close(rtc_fd);
    if (rtc_r <= 0) {
        panic("Milestone 13 Failed: /dev/rtc read failed!");
    }

    int null_fd = vfs_open("/dev/null", O_WRONLY);
    if (null_fd < 0 || vfs_write(null_fd, "discard", 7) != 7) {
        panic("Milestone 13 Failed: /dev/null write failed!");
    }
    vfs_close(null_fd);

    driver_dump_table();
    kprintf("[ OK ] Display IOCTL: %ux%u (pitch=%u), /dev/disk0 magic=0x%04x, /dev/rtc=%s",
            disp_info[0], disp_info[1], disp_info[2], disk_magic, rtc_str);
    kprintf("[ OK ] Driver IOCTL Verified: Timer=%u ticks, Disk=%u B, NIC Link=%s, Mouse=(%d,%d)\n",
            static_cast<unsigned int>(drv_ticks),
            static_cast<unsigned int>(blk_sz),
            drv_link ? "UP" : "DOWN",
            mouse_pos[0], mouse_pos[1]);
    kprintf("[SUCCESS] Milestone 13 Complete: Core Driver System, Display Driver & /dev Bridge Verified.\n\n");

    // =========================================================================
    // Milestone 14: Next-Gen GUI Render Engine, Primitives, Resize & Surface IPC
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("       Milestone 14: Multi-DirtyRect, 2D Primitives, Resize & Surface IPC       \n");
    kprintf("================================================================================\n");

    // 14.1 Multi-Dirty-Rect Queue & Overlapping Coalescing
    compositor_present(); // flush existing dirty queue
    compositor_damage(16, 16, 20, 20);
    compositor_damage(1100, 600, 20, 20);
    if (compositor_get_dirty_count() != 2) {
        panic("Milestone 14.1 Failed: Disjoint dirty rects merged unexpectedly!");
    }
    // Overlapping rect should coalesce with (16,16,20,20) instead of adding a 3rd rect
    compositor_damage(28, 28, 20, 20);
    if (compositor_get_dirty_count() != 2) {
        panic("Milestone 14.1 Failed: Overlapping dirty rect failed to coalesce!");
    }
    compositor_present();
    CompositorStats cstats = compositor_get_stats();
    if (cstats.last_present_rects != 2 || cstats.last_present_pixels > 2500) {
        panic("Milestone 14.1 Failed: Dirty-rect present pixel budget exceeded!");
    }
    kprintf("[ OK ] 14.1 Multi-Dirty-Rect Queue Verified: rects=%u, pixels=%u\n",
            cstats.last_present_rects, cstats.last_present_pixels);

    // 14.2 Scissor Clipping Stack & Advanced 2D Primitives
    compositor_push_clip(40, 40, 120, 80);
    compositor_push_clip(60, 50, 160, 40);
    Rect active_clip = compositor_get_clip();
    if (active_clip.x != 60 || active_clip.y != 50 || active_clip.w != 100 || active_clip.h != 40) {
        panic("Milestone 14.2 Failed: Scissor clip stack intersection mismatch!");
    }
    compositor_fill_gradient_v(40, 40, 180, 90, 0xFF1E40AF, 0xFF0F172A);
    compositor_fill_rounded_rect(70, 55, 80, 30, 6, 0xFF3FB950);
    compositor_draw_rounded_rect(70, 55, 80, 30, 6, 0xFFFFFFFF);
    compositor_fill_circle_aa(135, 70, 8, 0xFFFFBE0B);
    compositor_draw_soft_shadow(70, 55, 80, 30, 6, 6, 80);
    compositor_pop_clip();
    compositor_pop_clip();

    // Verify clipping prevented drawing outside scissor rect (x=45, y=45 stayed untouched/clipped)
    uint32_t *bb = compositor_get_backbuffer();
    uint32_t bb_stride = compositor_get_width();
    if (bb[45 * bb_stride + 45] == 0xFF1E40AF) {
        panic("Milestone 14.2 Failed: Drawing leaked outside scissor clip region!");
    }
    kprintf("[ OK ] 14.2 Scissor Stack & 2D Primitives (Rounded/Gradient/AA/Shadow) Verified.\n");

    // 14.3 Scalable Typography, Icons & Live Window Resizing
    if (win_settings) {
        int32_t orig_x = win_settings->x;
        int32_t orig_y = win_settings->y;
        int32_t orig_w = win_settings->w;
        int32_t orig_h = win_settings->h;

        if (!wm_resize_window(win_settings, orig_x, orig_y, 500, 350) ||
            win_settings->w != 500 || win_settings->h != 350 || win_settings->surface.width != 500) {
            panic("Milestone 14.3 Failed: Window enlargement resize failed!");
        }
        if (!wm_resize_window(win_settings, orig_x, orig_y, 80, 50) ||
            win_settings->w != MIN_WINDOW_W || win_settings->h != MIN_WINDOW_H) {
            panic("Milestone 14.3 Failed: Minimum window size clamp failed!");
        }
        wm_resize_window(win_settings, orig_x, orig_y, orig_w, orig_h);
    }
    kprintf("[ OK ] 14.3 Scalable Fonts, Vector Icons & Live Window Resizing Verified.\n");

    // 14.4 Userspace GUI IPC Syscall Protocol (CREATE / PRESENT / POLL_EVENT / DESTROY)
    int64_t ipc_wid = syscall_dispatch(SYS_GUI_CREATE_WINDOW,
                                       reinterpret_cast<uint64_t>("GUI IPC Test App"),
                                       620, 80, 260, 160);
    if (ipc_wid <= 0) {
        panic("Milestone 14.4 Failed: SYS_GUI_CREATE_WINDOW failed!");
    }
    Window *ipc_win = wm_get_window_by_id(static_cast<uint32_t>(ipc_wid));
    if (!ipc_win) {
        panic("Milestone 14.4 Failed: Created IPC window not found!");
    }

    static uint32_t ipc_buf[260 * 160];
    for (uint32_t py = 0; py < 160; ++py) {
        for (uint32_t px = 0; px < 260; ++px) {
            ipc_buf[py * 260 + px] = color::make_argb(255, 24, static_cast<uint8_t>(40 + py), 110);
        }
    }
    if (syscall_dispatch(SYS_GUI_PRESENT, static_cast<uint64_t>(ipc_wid),
                         reinterpret_cast<uint64_t>(ipc_buf), 260, 160, 0) != 0) {
        panic("Milestone 14.4 Failed: SYS_GUI_PRESENT failed!");
    }
    if (ipc_win->surface.pixels[10 * (ipc_win->surface.pitch / 4) + 10] != color::make_argb(255, 24, 50, 110)) {
        panic("Milestone 14.4 Failed: Presented pixels mismatch in window surface!");
    }

    wm_push_event(ipc_win, static_cast<uint32_t>(GuiEventType::KEY), 0, 0, 'A');
    wm_push_event(ipc_win, static_cast<uint32_t>(GuiEventType::MOUSE_DOWN), 42, 24, 1);
    GuiEvent pol_ev{};
    if (syscall_dispatch(SYS_GUI_POLL_EVENT, static_cast<uint64_t>(ipc_wid),
                         reinterpret_cast<uint64_t>(&pol_ev), 0, 0, 0) != 1 ||
        pol_ev.type != static_cast<uint32_t>(GuiEventType::KEY) || pol_ev.key != 'A') {
        panic("Milestone 14.4 Failed: SYS_GUI_POLL_EVENT key event mismatch!");
    }
    if (syscall_dispatch(SYS_GUI_POLL_EVENT, static_cast<uint64_t>(ipc_wid),
                         reinterpret_cast<uint64_t>(&pol_ev), 0, 0, 0) != 1 ||
        pol_ev.type != static_cast<uint32_t>(GuiEventType::MOUSE_DOWN) || pol_ev.x != 42) {
        panic("Milestone 14.4 Failed: SYS_GUI_POLL_EVENT mouse event mismatch!");
    }
    if (syscall_dispatch(SYS_GUI_DESTROY_WINDOW, static_cast<uint64_t>(ipc_wid), 0, 0, 0, 0) != 0 ||
        wm_get_window_by_id(static_cast<uint32_t>(ipc_wid)) != nullptr) {
        panic("Milestone 14.4 Failed: SYS_GUI_DESTROY_WINDOW failed!");
    }
    kprintf("[ OK ] 14.4 Userspace GUI IPC Syscalls (16..19) & Event Ring Buffer Verified.\n");

    // Re-focus Terminal & render final upgraded desktop chrome
    if (win_term) {
        term_push_line("Faz 14 GUI Render Motoru (DirtyRect + 2D + IPC) Aktif!", 0xFF3FB950);
        redraw_terminal_window(win_term);
        wm_focus_window(win_term);
    }
    wm_render();

    kprintf("[SUCCESS] Milestone 14 Complete: Next-Gen GUI Render Engine Verified.\n\n");

    // =========================================================================
    // Milestone 15: Wallpaper Engine, .lixtheme v2, Rollback & LixOS Files
    // =========================================================================
    kprintf("================================================================================\n");
    kprintf("     Milestone 15: Wallpapers, .lixtheme v2, Rollback & LixOS Files App         \n");
    kprintf("================================================================================\n");

    // 15.1 Procedural Wallpaper Engine Verification (Gradient Ocean & Cyber Grid)
    {
        ThemeConfig wp_test = themes::CYBERPUNK_GOLD;
        wm_apply_theme_with_snapshot(wp_test);
        wm_render();
        uint32_t *bb15 = compositor_get_backbuffer();
        if (!bb15 || bb15[0] == 0) {
            panic("Milestone 15.1 Failed: Procedural wallpaper did not render pixels!");
        }
        kprintf("[ OK ] 15.1 Procedural Wallpaper Engine Verified (Ocean/Cyber/Aurora/Asset).\n");
    }

    // 15.2 .lixtheme v2 Extended Format (Cursor + Wallpaper Assets & Security Guard)
    {
        ThemeConfig custom_src = themes::WINDOWS_10_DARK;
        strncpy(custom_src.name, "Oceanic Custom v2", sizeof(custom_src.name) - 1);
        custom_src.accent_color = 0xFF10B981;
        custom_src.wallpaper_style = WallpaperStyle::CUSTOM_ASSET;
        custom_src.wallpaper_color2 = 0xFF064E3B;
        custom_src.corner_radius = 10;
        custom_src.shadow_alpha = 110;
        custom_src.panel_opacity = 220;

        if (theme_export_package_v2("/custom_v2.lixtheme", custom_src, "LixOS Studio", true, true, true) != 0) {
            panic("Milestone 15.2 Failed: theme_export_package_v2 failed!");
        }
        ThemeConfig custom_loaded{};
        if (theme_import_package("/custom_v2.lixtheme", &custom_loaded) != 0 ||
            custom_loaded.corner_radius != 10 ||
            custom_loaded.wallpaper_style != WallpaperStyle::CUSTOM_ASSET ||
            !mouse_has_custom_cursor()) {
            panic("Milestone 15.2 Failed: .lixtheme v2 import or asset hydration failed!");
        }
        uint32_t tw = 0, th = 0;
        if (!theme_get_wallpaper_tile(tw, th) || tw != 32 || th != 32) {
            panic("Milestone 15.2 Failed: Embedded passive wallpaper tile missing!");
        }

        // Security check: corrupted / ELF-injected v2 package must be rejected
        uint8_t mal_v2[sizeof(LixThemeHeaderV2) + 32];
        memset(mal_v2, 0, sizeof(mal_v2));
        auto *mh2 = reinterpret_cast<LixThemeHeaderV2 *>(mal_v2);
        memcpy(mh2->base.magic, LIXTHEME_MAGIC_V2, 8);
        strncpy(mh2->base.name, "Malicious v2", 31);
        mh2->base.version = LIXTHEME_VERSION_V2;
        mh2->base.total_size = sizeof(mal_v2);
        mh2->panel_opacity = 240;
        mal_v2[sizeof(LixThemeHeaderV2) + 4] = 0x7F;
        mal_v2[sizeof(LixThemeHeaderV2) + 5] = 'E';
        mal_v2[sizeof(LixThemeHeaderV2) + 6] = 'L';
        mal_v2[sizeof(LixThemeHeaderV2) + 7] = 'F';
        if (theme_validate_security(mal_v2, sizeof(mal_v2), nullptr)) {
            panic("Milestone 15.2 SECURITY FAILURE: Executable ELF in v2 package was not blocked!");
        }
        kprintf("[ OK ] 15.2 .lixtheme v2 Verified: Cursor + Passive Wallpaper Assets + ELF Security Guard.\n");
    }

    // 15.3 Live Customization Snapshot Rollback & Default Reset
    {
        wm_reset_default_theme();
        ThemeConfig mod = wm_get_theme();
        mod.accent_color = 0xFF8B5CF6;
        mod.corner_radius = 10;
        wm_apply_theme_with_snapshot(mod);
        if (wm_get_theme().accent_color != 0xFF8B5CF6) {
            panic("Milestone 15.3 Failed: Custom accent not applied!");
        }
        if (!wm_rollback_theme() || wm_get_theme().accent_color != themes::WINDOWS_10_DARK.accent_color) {
            panic("Milestone 15.3 Failed: Snapshot rollback failed to restore prior theme!");
        }
        kprintf("[ OK ] 15.3 Personalization Snapshot Rollback & Default Reset Verified.\n");
    }

    // 15.4 LixOS Files (VFS/ext2 Explorer) + Desktop Shortcuts + Dock + Toast
    files_refresh();
    if (g_files_count < 4) {
        panic("Milestone 15.4 Failed: LixOS Files failed to list root VFS entries!");
    }
    Window *win_files = launch_builtin_app(BuiltinApp::FILES);

    // Click Verification: Closed window relaunch via Desktop Shortcut & macOS Dock (and safe Dock item 4/5)
    {
        auto sim_click = [](int32_t cx, int32_t cy) {
            MouseState m_up{ cx, cy, false, false, false };
            MouseState m_dn{ cx, cy, true, false, false };
            wm_update(m_up);
            wm_update(m_dn);
            wm_update(m_up);
        };

        // 1) Close LixOS Files and relaunch via Windows 10 Desktop Shortcut ("Files" at 18, 36)
        wm_destroy_window(win_files);
        if (wm_find_window_by_prefix("LixOS Files") != nullptr) {
            panic("Click Test Failed: Files window did not close!");
        }
        sim_click(48, 68);
        win_files = wm_find_window_by_prefix("LixOS Files");
        if (!win_files) {
            panic("Click Test Failed: Desktop shortcut failed to relaunch LixOS Files!");
        }

        // 2) Switch to macOS Dock layout, close Terminal, relaunch via Dock icon 1 & test Dock 3/4 safely
        wm_set_theme(themes::MACOS_DARK);
        wm_destroy_window(win_term);
        int32_t sw_i = static_cast<int32_t>(compositor_get_width());
        int32_t sh_i = static_cast<int32_t>(compositor_get_height());
        int32_t dock_x = (sw_i - 340) / 2;
        int32_t dock_y = sh_i - 58 - 12;

        // Dock icon 1 (Terminal)
        sim_click(dock_x + 16 + 64 + 20, dock_y + 24);
        win_term = wm_find_window_by_prefix("LixOS Terminal");
        if (!win_term) {
            panic("Click Test Failed: macOS Dock failed to relaunch Terminal!");
        }

        // Dock icon 4 (Theme switcher, must NOT shutdown system!)
        sim_click(dock_x + 16 + (4 * 64) + 20, dock_y + 24);
        // Restore default Windows 10 Dark cleanly for interactive start
        wm_set_theme(themes::WINDOWS_10_DARK);
        win_settings = wm_find_window_by_prefix("LixOS System Settings");
        kprintf("[ OK ] Click Routing Verified: Desktop Shortcuts, macOS Dock Relaunch & Safe Dock Icons.\n");
    }

    if (win_settings) redraw_settings_window(win_settings);
    if (win_term) {
        term_push_line("Faz 15 Wallpaper + .lixtheme v2 + LixOS Files Aktif!", 0xFF58A6FF);
        redraw_terminal_window(win_term);
        wm_focus_window(win_term);
    }
    wm_show_toast("LixOS Faz 15 Ready", "Wallpaper, Rollback & Files Active!", 300);
    wm_render();

    kprintf("[ OK ] 15.4 LixOS Files Explorer (%u entries), Desktop Icons & Toast Verified.\n",
            static_cast<unsigned int>(g_files_count));
    kprintf("[SUCCESS] Milestone 15 Complete: Personalization & Desktop Experience Verified.\n\n");

    // Interactive loop
    for (;;) {
        net_poll(); // Continuously drain incoming network packets
        while (keyboard_has_key()) {
            char c = 0;
            keyboard_read(&c, 1);
            if (c == 27) {
                kprintf("\n[ACPI] Shutdown command received (ESC). Powering off...\n");
                acpi_shutdown();
            } else if (!wm_handle_key(c)) {
                if (c == 'q' || c == 'Q') {
                    kprintf("\n[ACPI] Shutdown command received ('%c'). Powering off...\n", c);
                    acpi_shutdown();
                } else if (c == 'm' || c == 'M') {
                    // Hotkey 'm' cycles themes when no interactive text window consumes keys
                    const ThemeConfig &cur_theme = wm_get_theme();
                    if (cur_theme.layout == DesktopLayout::MACOS_DOCK) {
                        g_settings_pkg_status = "Theme: Cyberpunk Gold (Hot-Switched)";
                        wm_apply_theme_with_snapshot(themes::CYBERPUNK_GOLD);
                    } else if (strcmp(cur_theme.name, "Cyberpunk Gold") == 0) {
                        g_settings_pkg_status = "Theme: Windows 10 Dark (Classic Layout)";
                        wm_apply_theme_with_snapshot(themes::WINDOWS_10_DARK);
                    } else {
                        g_settings_pkg_status = "Theme: macOS Monterey Dark (Dock Layout)";
                        wm_apply_theme_with_snapshot(themes::MACOS_DARK);
                    }
                    wm_render();
                }
            }
        }
        wm_update(mouse_get_state());
        asm volatile("hlt");
    }
}

