# LixOS v2 (Beta Release)

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE-MIT)
[![License: Apache 2.0](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE-APACHE)
[![Platform: x86_64](https://img.shields.io/badge/Platform-x86__64%20Freestanding-blueviolet.svg)](#)
[![Status: Beta](https://img.shields.io/badge/Status-v2.0.0--beta-success.svg)](#)

**LixOS v2** is a modern, 64-bit freestanding operating system designed and implemented from scratch for the `x86_64` architecture, booted via the modern [Limine](https://limine-bootloader.org/) boot protocol.

---

## 🌟 Key Features

### 🖥️ 1. Next-Gen GUI Compositor, Render Engine & Personalization (1920x1080 Full HD)
- **Multi-Dirty-Rect Compositor & Scissor Stack**: Disjoint dirty-rect queue (`MAX_DIRTY_RECTS = 32`) with overlapping rect coalescing and `MAX_SCISSOR_DEPTH = 16` clipping stack for low-overhead presentation.
- **Pure-Integer 2D Primitives**: Anti-aliased rounded rectangles and circles, vertical/horizontal linear gradients, soft window drop shadows, scaled bitmap typography, and procedural icons (`IconId`).
- **Window Manager & Interactive Desktop**: Live edge/corner window resizing, Z-order management, desktop shortcut icons, timed toast notifications, and the graphical **`LixOS Files`** VFS/ext2 explorer.
- **Dual Desktop Layouts**:
  - **Windows 10 Classic Style**: Taskbar with Start menu button, active running window tasklist, and live CMOS RTC clock/date tray.
  - **macOS / GNOME Dock Style**: Top system menu bar with a centered floating rounded dock and anti-aliased window controls.
- **Wallpaper Engine & `.lixtheme` v1/v2**: Procedural wallpapers (`Solid`, `Ocean`, `Cyber`, `Aurora`) and `.lixtheme` (`LIXTHM01` / `LIXTHM02`) packages supporting custom ARGB cursors (`CURSOR_ARGB`), passive wallpaper tiles, snapshot rollback, and strict passive-data security guardrails (blocking ELF/script payloads).
- **Userspace GUI Surface IPC**: `SYS_GUI_CREATE_WINDOW`, `SYS_GUI_PRESENT`, `SYS_GUI_POLL_EVENT`, and `SYS_GUI_DESTROY_WINDOW` syscalls backed by per-window event ring buffers.

### 🔌 2. Modular Driver System, PCI Probing & `/dev` VFS Bridge
- **Unified Driver Lifecycle**: Centralized driver table (`driver_register`, `driver_read`, `driver_write`, `driver_ioctl`, `driver_shutdown_all`) integrated cleanly into `acpi_shutdown()`.
- **PCI Bus Auto-Probing**: Descriptor-based hardware matching (`pci_driver_desc`, `pci_probe_all()`) for AHCI SATA storage and Intel e1000 Gigabit NIC alongside COM1 Serial, PS/2 Keyboard/Mouse, LAPIC Timer, CMOS RTC, and Linear Framebuffer Display (`DISPLAY_GET_INFO`).
- **`/dev` Device Filesystem (`devfs`)**: Exposes hardware devices cleanly via standard VFS paths (`/dev/serial`, `/dev/kbd`, `/dev/mouse`, `/dev/rtc`, `/dev/timer`, `/dev/disk0`, `/dev/fb0`, `/dev/null`).

### 💾 3. Storage & Cryptography Subsystem
- **AHCI SATA Driver**: Native PCI AHCI HBA controller discovery and 32-slot DMA command table execution.
- **VFS (Virtual File System)**: Unified file system abstraction supporting file descriptors, nodes, directories, device mountpoints, and sockets.
- **ext2 Filesystem**: Full read/write ext2 filesystem driver supporting directory trees, inodes, and file operations.
- **CryptFS (Transparent Disk Encryption)**: High-performance AES-256 in XTS mode with PBKDF2-HMAC-SHA256 key derivation.

### 🛡️ 4. Process Model, Syscalls & Userspace Shell
- **Hardware Isolation**: Ring 0 kernel / Ring 3 userspace separation via TSS RSP0 and MSRs (`STAR`, `LSTAR`, `SFMASK`, `EFER.SCE`).
- **Preemptive Round-Robin Multitasking**: Local APIC periodic timer-driven context switcher with per-process isolated PML4 address spaces.
- **ELF64 Dynamic Loader**: Validates and maps 64-bit ELF executables from ext2 disks into isolated user virtual memory.
- **Userspace Shell (`/sh.elf`)**: Interactive command-line shell with built-in commands (`pwd`, `cd`, `ls`, `cat`, `echo`, `help`) and external program execution (`sys_spawn`, `sys_waitpid`).

### 🌐 5. Network Stack & Socket API
- **Intel e1000 Gigabit NIC Driver**: PCI discovery (82540EM), 128 KB MMIO mapping, 32-descriptor RX/TX circular DMA rings.
- **Protocol Suite**:
  - IEEE 802.3 Ethernet framing (14-byte header, EtherType demux)
  - RFC 826 ARP (32-entry cache, automatic reply responder)
  - RFC 791 IPv4 (Routing, 16-bit Internet checksum, loopback routing)
  - RFC 792 ICMP (Ping Echo Request / Echo Reply responder)
  - RFC 768 UDP (Datagrams & port listener dispatch)
  - RFC 793 TCP (Active/passive open, three-way handshake `SYN` -> `SYN-ACK` -> `ACK`, data transfer, and clean `FIN` teardown)
- **POSIX Socket Syscall Interface**: `sys_socket`, `sys_bind`, `sys_connect`, `sys_send`, `sys_recv` mapped seamlessly to VFS file descriptors.
- **Userspace Network Client (`/netclient.elf`)**: Independent Ring 3 program executing TCP/UDP socket network transactions over the virtual network.

---

## 📁 Project Structure & Roadmaps

- `kernel/include/<mod>` & `kernel/src/<mod>`: Modular kernel subsystems (`core`, `arch`, `mm`, `proc`, `fs`, `crypto`, `drivers`, `net`, `gui`).
- `user/`: Standalone Ring 3 ELF userspace programs (`sh.cpp`, `netclient.cpp`, `hello.S`).
- Roadmaps & logs: [ROADMAP.md](ROADMAP.md) (Faz 1), [ROADMAP2.md](ROADMAP2.md) (Faz 2), [ROADMAP3.md](ROADMAP3.md) (Faz 3), and [süreç.md](süreç.md).

---

## 🏗️ Building and Running

### Prerequisites
- `clang++` (LLVM 15+ with `--target=x86_64-elf`)
- `ld.lld` (LLVM Linker)
- `xorriso` (for ISO creation)
- `qemu-system-x86_64` (for testing/emulation)
- WSL2 (for generating ext2 disk images via `mke2fs` and `debugfs`)

### Build Commands
```bash
# 1. Compile kernel and build bootable ISO:
make iso

# 2. Run under QEMU:
make run

# 3. Automated QEMU validation suite with 1920x1080 screenshot capture:
powershell -ExecutionPolicy Bypass -File ./run_test.ps1
```

---

## 📜 Dual License

LixOS is licensed under either of:

- **Apache License, Version 2.0** ([LICENSE-APACHE](LICENSE-APACHE) or http://www.apache.org/licenses/LICENSE-2.0)
- **MIT License** ([LICENSE-MIT](LICENSE-MIT) or http://opensource.org/licenses/MIT)

at your option.

