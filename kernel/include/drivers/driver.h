#ifndef LIXOS_DRIVER_H
#define LIXOS_DRIVER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum class driver_type {
    GENERIC,
    KEYBOARD,
    MOUSE,
    RTC,
    SERIAL,
    TIMER,
    POWER,
    STORAGE,
    NETWORK,
    DISPLAY
};

enum class driver_state : uint8_t {
    REGISTERED = 0,
    ACTIVE,
    FAILED,
    SHUTDOWN
};

// Standard Kernel Driver IOCTL Commands
namespace driver_ioctl_cmd {
    constexpr uint32_t GET_STATUS       = 0x0001; // arg: uint32_t* (1=active, 0=inactive)
    constexpr uint32_t SERIAL_HAS_DATA  = 0x0101; // arg: bool*
    constexpr uint32_t STORAGE_BLK_SIZE = 0x0201; // arg: uint32_t* (sector size in bytes)
    constexpr uint32_t NET_GET_MAC      = 0x0301; // arg: uint8_t[6]
    constexpr uint32_t NET_GET_LINK     = 0x0302; // arg: bool*
    constexpr uint32_t DISPLAY_GET_INFO = 0x0401; // arg: uint32_t[3] { width, height, pitch }
    constexpr uint32_t MOUSE_GET_POS    = 0x0501; // arg: int32_t[2] { x, y }
}

struct driver {
    const char   *name;
    driver_type   type;
    bool        (*init)(void);
    size_t      (*read)(void *buffer, size_t count);
    size_t      (*write)(const void *buffer, size_t count);
    int         (*ioctl)(uint32_t cmd, void *arg) = nullptr;
    void        (*shutdown)(void) = nullptr;
};

struct driver_info {
    const driver *drv;
    driver_state  state;
    uint64_t      read_calls;
    uint64_t      write_calls;
    uint64_t      ioctl_calls;
};

// Register a hardware driver into the kernel registry
bool driver_register(const driver *drv);

// Initialize all newly registered (not yet initialized) drivers
void driver_init_all(void);

// Gracefully shut down all active drivers in reverse registration order
void driver_shutdown_all(void);

// Find a registered driver by type or exact name
const driver *driver_find(driver_type type);
const driver *driver_find_by_name(const char *name);

// Inspect driver registry and statistics
size_t driver_get_count(void);
const driver_info *driver_get_info(size_t index);
const char *driver_state_to_string(driver_state state);
void driver_dump_table(void);

// Unified Kernel Driver Dispatch APIs (with call accounting)
size_t driver_read(driver_type type, void *buffer, size_t count);
size_t driver_write(driver_type type, const void *buffer, size_t count);
int    driver_ioctl(driver_type type, uint32_t cmd, void *arg);

#endif // LIXOS_DRIVER_H
