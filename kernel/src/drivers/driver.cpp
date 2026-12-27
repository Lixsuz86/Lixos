#include "driver.h"
#include "string.h"
#include "kprint.h"

namespace {
    constexpr size_t MAX_DRIVERS = 32;
    driver_info g_drivers[MAX_DRIVERS];
    size_t g_driver_count = 0;

    driver_info *find_entry_by_type(driver_type type) {
        for (size_t i = 0; i < g_driver_count; ++i) {
            if (g_drivers[i].drv && g_drivers[i].drv->type == type) {
                return &g_drivers[i];
            }
        }
        return nullptr;
    }
}

bool driver_register(const driver *drv) {
    if (!drv || !drv->name || g_driver_count >= MAX_DRIVERS) {
        return false;
    }

    // Prevent duplicate registrations
    for (size_t i = 0; i < g_driver_count; ++i) {
        if (g_drivers[i].drv == drv || strcmp(g_drivers[i].drv->name, drv->name) == 0) {
            return true;
        }
    }

    g_drivers[g_driver_count].drv         = drv;
    g_drivers[g_driver_count].state       = driver_state::REGISTERED;
    g_drivers[g_driver_count].read_calls  = 0;
    g_drivers[g_driver_count].write_calls = 0;
    g_drivers[g_driver_count].ioctl_calls = 0;
    g_driver_count++;
    return true;
}

void driver_init_all(void) {
    size_t pending = 0;
    for (size_t i = 0; i < g_driver_count; ++i) {
        if (g_drivers[i].state == driver_state::REGISTERED) {
            pending++;
        }
    }
    if (pending == 0) return;

    kprintf("[DRV ] Initializing Hardware Drivers (%u pending, %u total):\n",
            static_cast<unsigned int>(pending),
            static_cast<unsigned int>(g_driver_count));

    for (size_t i = 0; i < g_driver_count; ++i) {
        if (g_drivers[i].state != driver_state::REGISTERED) {
            continue;
        }
        const driver *drv = g_drivers[i].drv;
        bool ok = true;
        if (drv && drv->init) {
            ok = drv->init();
        }
        g_drivers[i].state = ok ? driver_state::ACTIVE : driver_state::FAILED;
        kprintf("       [%u] Driver '%s': %s\n",
                static_cast<unsigned int>(i),
                drv->name,
                ok ? "OK" : "FAILED");
    }
}

void driver_shutdown_all(void) {
    kprintf("[DRV ] Shutting down active drivers...\n");
    for (size_t rev = g_driver_count; rev > 0; --rev) {
        size_t i = rev - 1;
        if (g_drivers[i].state == driver_state::ACTIVE && g_drivers[i].drv) {
            if (g_drivers[i].drv->shutdown) {
                g_drivers[i].drv->shutdown();
            }
            g_drivers[i].state = driver_state::SHUTDOWN;
        }
    }
}

const driver *driver_find(driver_type type) {
    driver_info *entry = find_entry_by_type(type);
    return entry ? entry->drv : nullptr;
}

const driver *driver_find_by_name(const char *name) {
    if (!name) return nullptr;
    for (size_t i = 0; i < g_driver_count; ++i) {
        if (g_drivers[i].drv && strcmp(g_drivers[i].drv->name, name) == 0) {
            return g_drivers[i].drv;
        }
    }
    return nullptr;
}

size_t driver_get_count(void) {
    return g_driver_count;
}

const driver_info *driver_get_info(size_t index) {
    if (index >= g_driver_count) return nullptr;
    return &g_drivers[index];
}

const char *driver_state_to_string(driver_state state) {
    switch (state) {
        case driver_state::REGISTERED: return "REGISTERED";
        case driver_state::ACTIVE:     return "ACTIVE";
        case driver_state::FAILED:     return "FAILED";
        case driver_state::SHUTDOWN:   return "SHUTDOWN";
        default:                       return "UNKNOWN";
    }
}

void driver_dump_table(void) {
    kprintf("[DRV ] Registered Kernel Driver Table (%u entries):\n",
            static_cast<unsigned int>(g_driver_count));
    for (size_t i = 0; i < g_driver_count; ++i) {
        const driver_info &info = g_drivers[i];
        kprintf("       [%u] %s | %s | R:%u W:%u IOCTL:%u\n",
                static_cast<unsigned int>(i),
                info.drv ? info.drv->name : "(null)",
                driver_state_to_string(info.state),
                static_cast<unsigned int>(info.read_calls),
                static_cast<unsigned int>(info.write_calls),
                static_cast<unsigned int>(info.ioctl_calls));
    }
}

size_t driver_read(driver_type type, void *buffer, size_t count) {
    driver_info *entry = find_entry_by_type(type);
    if (!entry || entry->state != driver_state::ACTIVE || !entry->drv || !entry->drv->read) {
        return 0;
    }
    entry->read_calls++;
    return entry->drv->read(buffer, count);
}

size_t driver_write(driver_type type, const void *buffer, size_t count) {
    driver_info *entry = find_entry_by_type(type);
    if (!entry || entry->state != driver_state::ACTIVE || !entry->drv || !entry->drv->write) {
        return 0;
    }
    entry->write_calls++;
    return entry->drv->write(buffer, count);
}

int driver_ioctl(driver_type type, uint32_t cmd, void *arg) {
    driver_info *entry = find_entry_by_type(type);
    if (!entry || entry->state != driver_state::ACTIVE || !entry->drv) {
        return -1;
    }
    entry->ioctl_calls++;
    if (entry->drv->ioctl) {
        return entry->drv->ioctl(cmd, arg);
    }
    if (cmd == driver_ioctl_cmd::GET_STATUS && arg) {
        *static_cast<uint32_t *>(arg) = 1;
        return 0;
    }
    return -1;
}
