#include "devfs.h"
#include "driver.h"
#include "ahci.h"
#include "rtc.h"
#include "mouse.h"
#include "heap.h"
#include "string.h"

namespace {
    enum class dev_kind : uint8_t {
        ROOT = 0,
        SERIAL,
        KBD,
        MOUSE,
        RTC,
        TIMER,
        DISK0,
        FB0,
        NULL_DEV
    };

    struct dev_entry {
        const char   *name;
        dev_kind      kind;
        vfs_node_type type;
        uint16_t      mode;
        vfs_node      node;
    };

    constexpr size_t DEV_COUNT = 8;
    vfs_node g_dev_root{};
    dev_entry g_devs[DEV_COUNT]{};
    bool g_devfs_initialized = false;

    size_t uint_to_str(uint64_t val, char *buf) {
        if (val == 0) {
            buf[0] = '0';
            buf[1] = '\0';
            return 1;
        }
        char tmp[24];
        size_t idx = 0;
        while (val > 0) {
            tmp[idx++] = static_cast<char>('0' + (val % 10));
            val /= 10;
        }
        for (size_t i = 0; i < idx; ++i) {
            buf[i] = tmp[idx - 1 - i];
        }
        buf[idx] = '\0';
        return idx;
    }

    int64_t read_formatted_text(const char *txt, uint64_t offset, size_t size, void *buffer) {
        size_t len = strlen(txt);
        if (offset >= len) return 0;
        size_t avail = len - static_cast<size_t>(offset);
        size_t n = (size < avail) ? size : avail;
        memcpy(buffer, txt + offset, n);
        return static_cast<int64_t>(n);
    }

    int64_t devfs_read(vfs_node *node, uint64_t offset, size_t size, void *buffer) {
        if (!node || !buffer || size == 0) return -1;
        dev_entry *ent = static_cast<dev_entry *>(node->private_data);
        if (!ent) return -1;

        switch (ent->kind) {
            case dev_kind::SERIAL:
                return static_cast<int64_t>(driver_read(driver_type::SERIAL, buffer, size));

            case dev_kind::KBD:
                return static_cast<int64_t>(driver_read(driver_type::KEYBOARD, buffer, size));

            case dev_kind::MOUSE:
                return static_cast<int64_t>(driver_read(driver_type::MOUSE, buffer, size));

            case dev_kind::RTC: {
                rtc_time t{};
                if (driver_read(driver_type::RTC, &t, sizeof(t)) != sizeof(t)) return -1;
                char txt[32];
                uint_to_str(t.year, txt);
                size_t p = strlen(txt);
                txt[p++] = '-';
                txt[p++] = static_cast<char>('0' + ((t.month / 10) % 10));
                txt[p++] = static_cast<char>('0' + (t.month % 10));
                txt[p++] = '-';
                txt[p++] = static_cast<char>('0' + ((t.day / 10) % 10));
                txt[p++] = static_cast<char>('0' + (t.day % 10));
                txt[p++] = ' ';
                txt[p++] = static_cast<char>('0' + ((t.hour / 10) % 10));
                txt[p++] = static_cast<char>('0' + (t.hour % 10));
                txt[p++] = ':';
                txt[p++] = static_cast<char>('0' + ((t.minute / 10) % 10));
                txt[p++] = static_cast<char>('0' + (t.minute % 10));
                txt[p++] = ':';
                txt[p++] = static_cast<char>('0' + ((t.second / 10) % 10));
                txt[p++] = static_cast<char>('0' + (t.second % 10));
                txt[p++] = '\n';
                txt[p]   = '\0';
                return read_formatted_text(txt, offset, size, buffer);
            }

            case dev_kind::TIMER: {
                uint64_t ticks = 0;
                if (driver_read(driver_type::TIMER, &ticks, sizeof(ticks)) != sizeof(ticks)) return -1;
                char txt[32];
                size_t n = uint_to_str(ticks, txt);
                txt[n++] = '\n';
                txt[n]   = '\0';
                return read_formatted_text(txt, offset, size, buffer);
            }

            case dev_kind::FB0: {
                uint32_t info[3] = {0, 0, 0};
                if (driver_ioctl(driver_type::DISPLAY, driver_ioctl_cmd::DISPLAY_GET_INFO, info) != 0) {
                    return -1;
                }
                char txt[64];
                char num[24];
                uint_to_str(info[0], txt);
                strcat(txt, "x");
                uint_to_str(info[1], num);
                strcat(txt, num);
                strcat(txt, "x32 (pitch=");
                uint_to_str(info[2], num);
                strcat(txt, num);
                strcat(txt, ")\n");
                return read_formatted_text(txt, offset, size, buffer);
            }

            case dev_kind::DISK0: {
                if (!disk_is_available()) return -1;
                uint8_t sec[SECTOR_SIZE];
                uint8_t *dst = static_cast<uint8_t *>(buffer);
                size_t done = 0;
                while (done < size) {
                    uint64_t cur = offset + done;
                    uint64_t lba = cur / SECTOR_SIZE;
                    size_t sec_off = static_cast<size_t>(cur % SECTOR_SIZE);
                    size_t chunk = SECTOR_SIZE - sec_off;
                    if (chunk > size - done) chunk = size - done;

                    if (!disk_read_sectors(lba, 1, sec)) {
                        return done > 0 ? static_cast<int64_t>(done) : -1;
                    }
                    memcpy(dst + done, sec + sec_off, chunk);
                    done += chunk;
                }
                return static_cast<int64_t>(done);
            }

            case dev_kind::NULL_DEV:
                return 0;

            default:
                return -1;
        }
    }

    int64_t devfs_write(vfs_node *node, uint64_t offset, size_t size, const void *buffer) {
        if (!node || !buffer) return -1;
        dev_entry *ent = static_cast<dev_entry *>(node->private_data);
        if (!ent) return -1;

        switch (ent->kind) {
            case dev_kind::SERIAL:
                return static_cast<int64_t>(driver_write(driver_type::SERIAL, buffer, size));

            case dev_kind::DISK0: {
                if (!disk_is_available()) return -1;
                uint8_t sec[SECTOR_SIZE];
                const uint8_t *src = static_cast<const uint8_t *>(buffer);
                size_t done = 0;
                while (done < size) {
                    uint64_t cur = offset + done;
                    uint64_t lba = cur / SECTOR_SIZE;
                    size_t sec_off = static_cast<size_t>(cur % SECTOR_SIZE);
                    size_t chunk = SECTOR_SIZE - sec_off;
                    if (chunk > size - done) chunk = size - done;

                    if (sec_off > 0 || chunk < SECTOR_SIZE) {
                        if (!disk_read_sectors(lba, 1, sec)) {
                            return done > 0 ? static_cast<int64_t>(done) : -1;
                        }
                    }
                    memcpy(sec + sec_off, src + done, chunk);
                    if (!disk_write_sectors(lba, 1, sec)) {
                        return done > 0 ? static_cast<int64_t>(done) : -1;
                    }
                    done += chunk;
                }
                return static_cast<int64_t>(done);
            }

            case dev_kind::NULL_DEV:
                return static_cast<int64_t>(size);

            default:
                return -1;
        }
    }

    int devfs_open(vfs_node *node, uint32_t flags) {
        (void)node;
        (void)flags;
        return 0;
    }

    int devfs_close(vfs_node *node) {
        (void)node;
        return 0;
    }

    int devfs_readdir(vfs_node *node, uint32_t index, vfs_dirent *out_dirent) {
        if (!node || !out_dirent || node != &g_dev_root) return -1;
        if (index >= DEV_COUNT) return 0;

        out_dirent->inode = g_devs[index].node.inode;
        out_dirent->type  = g_devs[index].node.type;
        strncpy(out_dirent->name, g_devs[index].name, sizeof(out_dirent->name) - 1);
        out_dirent->name[sizeof(out_dirent->name) - 1] = '\0';
        return 1;
    }

    vfs_node *devfs_finddir(vfs_node *node, const char *name) {
        if (!node || !name || node != &g_dev_root) return nullptr;
        for (size_t i = 0; i < DEV_COUNT; ++i) {
            if (strcmp(g_devs[i].name, name) == 0) {
                return &g_devs[i].node;
            }
        }
        return nullptr;
    }

    vfs_operations g_devfs_ops = {
        devfs_read,
        devfs_write,
        devfs_open,
        devfs_close,
        devfs_readdir,
        devfs_finddir,
        nullptr,
        nullptr,
        nullptr
    };

    void init_dev_entry(size_t idx, const char *name, dev_kind kind, vfs_node_type type, uint16_t mode) {
        g_devs[idx].name = name;
        g_devs[idx].kind = kind;
        g_devs[idx].type = type;
        g_devs[idx].mode = mode;

        vfs_node &n = g_devs[idx].node;
        memset(&n, 0, sizeof(n));
        strncpy(n.name, name, sizeof(n.name) - 1);
        n.type         = type;
        n.mode         = mode;
        n.inode        = static_cast<uint32_t>(1000 + idx);
        n.ops          = &g_devfs_ops;
        n.private_data = &g_devs[idx];
    }
}

vfs_node *devfs_create_root(void) {
    if (!g_devfs_initialized) {
        memset(&g_dev_root, 0, sizeof(g_dev_root));
        strcpy(g_dev_root.name, "dev");
        g_dev_root.type  = vfs_node_type::DIRECTORY;
        g_dev_root.mode  = 0755;
        g_dev_root.inode = 999;
        g_dev_root.ops   = &g_devfs_ops;

        init_dev_entry(0, "serial", dev_kind::SERIAL,   vfs_node_type::CHARDEVICE,  0666);
        init_dev_entry(1, "kbd",    dev_kind::KBD,      vfs_node_type::CHARDEVICE,  0444);
        init_dev_entry(2, "mouse",  dev_kind::MOUSE,    vfs_node_type::CHARDEVICE,  0444);
        init_dev_entry(3, "rtc",    dev_kind::RTC,      vfs_node_type::CHARDEVICE,  0444);
        init_dev_entry(4, "timer",  dev_kind::TIMER,    vfs_node_type::CHARDEVICE,  0444);
        init_dev_entry(5, "disk0",  dev_kind::DISK0,    vfs_node_type::BLOCKDEVICE, 0660);
        init_dev_entry(6, "fb0",    dev_kind::FB0,      vfs_node_type::CHARDEVICE,  0660);
        init_dev_entry(7, "null",   dev_kind::NULL_DEV, vfs_node_type::CHARDEVICE,  0666);

        g_devfs_initialized = true;
    }
    return &g_dev_root;
}
