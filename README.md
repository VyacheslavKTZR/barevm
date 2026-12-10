# Pronin VM BareVM

Version 26.12-rc2 (pre-release).

A desktop front end for QEMU that reproduces the VirtualBox 6.1 interface.
Written in C++17 with Qt 6 Widgets; virtual machines run on QEMU.

[![License: BSD-2-Clause](https://img.shields.io/badge/license-BSD--2--Clause-blue.svg)](LICENSE)
[![Qt](https://img.shields.io/badge/Qt-6.5%2B-41cd52.svg)](https://www.qt.io/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c.svg)](https://en.cppreference.com/w/cpp/17)
[![CMake 3.16+](https://img.shields.io/badge/CMake-3.16%2B-064f8c.svg)](https://cmake.org/)
[![Platforms](https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey.svg)]()
[![QEMU](https://img.shields.io/badge/requires-QEMU-orange.svg)](https://www.qemu.org/)

## Why this exists

VirtualBox 7 replaced the 6.x interface: it moved to a multi-window layout,
rewrote the settings dialogs and dropped parts of the old workflow. VirtualBox
6.1 is no longer maintained and does not build against current kernels and
distributions. Pronin VM BareVM keeps the 6.1 layout — one main window, a machine list, a
details pane, the same settings dialog — and runs the machines on QEMU.

## Features

**Main window**

- Machine list with OS icon, name and state (Powered off / Running / Paused /
  Saved / Error).
- Toolbar: Create, Settings, Reset, Start (with a "Start Headless (VNC)"
  drop-down).
- Details pane grouped like VirtualBox: General, System, Display, Storage,
  Audio, Network, USB, Shared folders, Description.
- Preview pane with a live guest screenshot via QMP `screendump`, refreshed
  every 1.5 s.
- Activity log in `barevm.log`; startup errors are shown in a dialog.

**Machine control**

- QMP over a unix socket (Linux, macOS) or loopback TCP (Windows): pause,
  resume, reset, ACPI shutdown with a forced-kill timeout, `savevm`.
- Snapshot panel: create, restore (`-loadvm`), delete. Restoring after a
  hardware change shows which settings differ instead of failing inside QEMU.
- Acceleration is probed on the host: KVM (`/dev/kvm` writable),
  WHPX (Windows Hypervisor Platform feature), HVF (macOS), otherwise TCG. The
  log records which backend was chosen and why the accelerated one is missing.
- Disk creation through `qemu-img` (QCOW2), optical and floppy images,
  USB xHCI, VNC server, serial console, session recording.

**Guest screen**

QEMU runs with `-display none -vnc 127.0.0.1:port` and Pronin VM BareVM draws the screen
itself with a built-in RFB client, so the guest appears in a child window with
its own menu bar, toolbar and a bottom panel (resolution, scaling, optical
drive, FPS, acceleration). Keyboard and mouse are forwarded over VNC; the grab
is released with Right Ctrl. Closing a running machine's window asks whether to
shut down, power off, reset or keep running. A 3D-accelerated guest opens QEMU's
own window instead, because a GL surface cannot be carried over VNC.

**Settings and creation**

Category list with icons, validation at the bottom, and the same pages as
VirtualBox: memory and boot order, chipset, pointing device, EFI, CPU model,
core count, acceleration, disk controller and cache, audio, network adapter and
mode, port forwarding, MAC address, USB filters, shared folders, monitors,
serial console and free-form QEMU arguments. The creation wizard has a
"name and OS type" page and a "hardware" page, plus an expert mode that merges
them.

## Requirements

- Qt 6.5 or newer with Widgets, Network and Svg
- QEMU: `qemu-system-x86_64` and `qemu-img` on `PATH`
- CMake 3.16 or newer and Ninja (or Make)
- Optional hardware virtualization: KVM on Linux, WHPX on Windows, HVF on macOS

Debian/Ubuntu:

```bash
sudo apt install qt6-base-dev qt6-svg-dev qt6-base-dev-tools \
                 ninja-build build-essential qemu-system-x86 qemu-utils
```

Windows with MSYS2:

```bash
pacman -S mingw-w64-x86_64-qt6-base mingw-w64-x86_64-qt6-svg \
          mingw-w64-x86_64-qemu mingw-w64-x86_64-cmake \
          mingw-w64-x86_64-ninja mingw-w64-x86_64-gcc
```

Also enable the optional "Windows Hypervisor Platform" feature, otherwise QEMU
falls back to TCG.

## Build

Linux / macOS:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/BareVM
```

Windows (MSYS2 MinGW64 shell, `windeployqt` next to the binary so the Qt DLLs
and plugins are found):

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
windeployqt --release build/BareVM.exe
./build/BareVM.exe
```

Tests are not included. The application needs QEMU: when the executable is not
found, start buttons stay disabled and a banner points at the missing
requirement.

## Platform support

| | Linux | Windows | macOS |
|---|---|---|---|
| Acceleration | KVM | WHPX | HVF |
| QMP transport | unix socket | loopback TCP | unix socket |
| Audio (auto) | PipeWire, PulseAudio, none | DirectSound | CoreAudio |
| Framebuffer | built-in VNC window | built-in VNC window | built-in VNC window |
| Firmware search | `/usr/share/OVMF`, QEMU `share/` | QEMU `share/qemu`, `C:/Program Files/qemu/share` | Homebrew `share/qemu` |

Linux is the primary target. Windows is built and cross-compiled from Linux.
The macOS backend is written but has neither been built nor tested.

## Limitations

- QEMU on Windows has no 9p, so shared folders are hidden there and the machine
  starts without them; the log records it.
- Bridged networking (`-netdev bridge`) works on Linux only. Elsewhere the option
  is hidden and a bridged machine falls back to NAT.
- Host AIO `native` and `io_uring` are Linux-only; other platforms get `threads`.
- x86_64 guests only; there is no ARM or other architecture support.
- No 3D acceleration in the built-in window.
- On Linux the app forces the xcb platform (XWayland), because Qt cannot grab
  mouse and keyboard for plain widgets on Wayland.
- One machine process per entry; there is no clustering, migration or remote
  management.

## Data locations

Configuration in `vms.json`, disks and snapshots in `disks/`, log in
`barevm.log`, all under `QStandardPaths::AppDataLocation`
(`~/.local/share/BareVM/` on Linux).

## License

BSD 2-Clause — see [LICENSE](LICENSE).
