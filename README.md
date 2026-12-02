# ZyrecaOS Research Project (`os.zyreca.com`)

A dedicated research workspace for building **ZyrecaOS (`os.zyreca.com`)** — a lightweight, universal Linux-based Operating System built from the ground up with a compiled universal **Linux 7.3.7 (`x86_64`)** kernel, pure upstream static **`musl` BusyBox `1.38.0`** (zero distro-branded userland), a custom static **C `PID 1` service manager** (`stage1_init` + `init` + `osctl` + `/etc/zyreca/services.conf` + `/var/log/`), automatic **Ethernet + saved Wi-Fi + NTP clock sync + `zram` compressed swap**, real-laptop **Wi-Fi/NIC/i915 firmware**, full **GPT/UEFI/Legacy BIOS system installer (`zyreca-install`)** & **partition manager (`zyreca-part`)**, **`zpkg`** package manager (`https://os.zyreca.com/repo/x86_64`), **`nano`**, **`curl`**, **`dropbear` SSH**, and a **hybrid BIOS + UEFI Live ISO**, with future expansion planned for `PipeWire`/`Mesa` Wayland desktop and **ARM64 (`aarch64`)** targets.

---

## Project Structure

```text
G:\CustomOS-Research\
├── README.md                              # Project overview & quickstart
├── docs\
│   ├── BUILD_GUIDE.md                     # Complete step-by-step reproducible kernel & OS build guide
│   ├── ZPKG_GUIDE.md                      # zpkg package format, CLI usage & os.zyreca.com repo hosting guide
│   └── ROADMAP.md                         # Next stages: Desktop UI, ARM64
├── src\
│   ├── init\
│   │   ├── stage1_init.c                  # Early initramfs C PID 1 (Live SquashFS/Overlay OR root=UUID ext4)
│   │   ├── init.c                         # Stage-2 C PID 1 service manager (/etc/zyreca/services.conf, uevent, logs)
│   │   ├── osctl.c                        # CLI control client (status, start/stop/restart/logs, coldplug, poweroff)
│   │   ├── zyreca_bios_boot.c             # Legacy BIOS MBR + GPT core.img bootloader installer
│   │   ├── zyreca_sudo.c                  # Static musl setuid privilege runner (/bin/sudo + /bin/doas)
│   │   ├── ipc.h                          # Unix socket IPC & ZyrecaOS branding constants
│   │   └── Makefile                       # Compiles stripped static musl binaries
│   └── tools\                             # ZyrecaOS CLI shell tools
│       ├── zyreca-net                     # Auto Ethernet + saved Wi-Fi (/etc/wpa_supplicant.conf) DHCP bring-up
│       ├── zyreca-wifi                    # Wi-Fi scan/connect/saved/forget CLI (iw + wpa_supplicant + udhcpc)
│       ├── zyreca-part                    # Interactive & CLI Partition/Disk Manager (fdisk/sfdisk/wipefs/mkfs)
│       ├── zyreca-install                 # Guided & CLI System Installer (GPT + UEFI + BIOS + user/root setup)
│       ├── zyreca-user                    # Multi-user & superuser (wheel/sudo, optional blank password) manager
│       ├── zyreca-power                   # Battery, thermal, backlight brightness, CPU governor & zram manager
│       ├── zyreca-info                    # Hardware/system/network/battery/disk CLI summary
│       ├── zyreca-upgrade                 # In-place SSD & signed-zpkg OS upgrader (preserves /home, users, Wi-Fi)
│       └── zpkg                           # Ed25519-signed HTTPS .zpkg package manager (os.zyreca.com)
│   └── desktop\                           # Custom C Wayland Compositor & Shell UI (branch desktop)
│       ├── zyreca-wm.c                    # wlroots 0.18 compositor (xdg-shell, layer-shell, titlebars, tiling)
│       ├── zyreca-bar.c                   # wlr-layer-shell + Cairo top status bar (CPU, RAM, Net, clock, triggers)
│       ├── zyreca-dock.c                  # Floating capsule app dock
│       ├── zyreca-launcher.c              # Searchable application & power overlay modal (--power)
│       ├── zyreca-session                 # seatd + PipeWire + Wayland session launcher
│       ├── zyreca_theme.h                 # Obsidian #0A0A0A + Neon-Lime #C6F432 palette & layout geometry
│       └── Makefile                       # Cross-compiles stripped dynamic musl binaries
├── scripts\
│   ├── 01-install-toolchain.sh            # Install WSL2/Ubuntu kernel, musl, SquashFS & UEFI ISO tools
│   ├── 02-configure-kernel.sh             # Configure universal modular Linux 7.3.7 (.config)
│   ├── 03-build-kernel.sh                 # Compile bzImage + 6,082 stripped .ko modules
│   ├── 04-build-initramfs-and-iso.sh      # Compile C PID 1 & GRUB payloads, build CLI or Desktop ISO (`EDITION=cli|desktop`)
│   ├── 05-build-busybox.sh                # Compile upstream BusyBox 1.38.0 statically with musl-gcc
│   ├── 06-build-network-userland.sh       # Build static musl zlib, libnl, OpenSSL, iw, wpa_supplicant, dropbear, curl
│   ├── 07-fetch-firmware.sh               # Sparse-fetch upstream laptop Wi-Fi, NIC, Bluetooth & i915 firmware
│   ├── 08-build-disk-tools.sh             # Build static musl dosfstools, e2fsprogs & util-linux disk/partition tools
│   ├── 09-build-cli-extras.sh             # Build static musl ncurses-6.6 & GNU nano 8.7.1
│   ├── build-zpkg.sh                      # Pack .tar.xz .zpkg (<25 MiB) & Ed25519-sign INDEX.txt.sig
│   ├── 10-build-zpkg-repo.sh              # Build htop, zyreca-tools, zyreca-base, zyreca-kernel & amdgpu fw
│   ├── 11-build-musl-cross.sh             # Build x86_64-linux-musl GCC 14.2 + musl 1.2.5 cross-compiler & UAPI
│   ├── 12-build-native-dev-zpkg.sh        # Build native ZyrecaOS gcc/g++/binutils/make/musl-dev/dev-essentials .zpkg
│   ├── 13-build-python3-zpkg.sh           # Cross-compile Python 3.13.2 + OpenSSL/sqlite3/ffi/pip/venv .zpkg
│   ├── 14-build-cli-extras-zpkg.sh        # Cross-compile pciutils, usbutils, alsa-utils, ethtool, rfkill, git, tmux, vim, bash, tree, unzip, rsync
│   ├── 15-build-gui-base-zpkg.sh          # Cross-compile Wayland 1.23, seatd, libinput, Mesa 24.3, Cairo, PipeWire 1.2 .zpkg
│   ├── 16-build-wlroots-and-apps-zpkg.sh  # Cross-compile wlroots 0.18.2, foot 1.20.2 & custom zyreca-desktop .zpkg
│   ├── 17-build-chromium-zpkg.sh          # Assemble standalone musl Wayland Chromium .zpkg for GitHub Releases
│   ├── import-alpine-zpkg.sh              # apk2zpkg host converter for Alpine musl 1.2.5 utilities
│   ├── boot-qemu.ps1                      # Launch in QEMU (-Uefi, -Desktop, -Graphical, or serial)
│   └── write-usb.ps1                      # Guarded raw DD USB flasher for real UEFI/BIOS hardware
├── source\
│   ├── linux-7.3.7\                       # Upstream Linux 7.3.7 tarball + SHA-256
│   ├── busybox\                           # Upstream BusyBox 1.38.0 tarball + SHA-256
│   ├── network\                           # Upstream zlib, libnl, OpenSSL, iw, wpa_supplicant, regdb, dropbear, curl
│   ├── disk\                              # Upstream dosfstools-4.2, e2fsprogs-1.47.4, util-linux-2.42.4
│   ├── tools\                             # Upstream ncurses-6.6, nano-8.7.1 & htop-3.5.3 + SHA-256
│   ├── dev\                               # Upstream musl 1.2.5, binutils 2.44, gcc 14.2, gmp/mpfr/mpc, make 4.4.1 + SHA-256
│   ├── python\                            # Upstream Python 3.13.2, libffi, sqlite3, bzip2, xz, expat + SHA-256
│   └── gui\                               # Upstream Wayland, seatd, libinput, Mesa, Cairo, PipeWire, wlroots, foot + SHA-256
├── repo\
│   └── x86_64\                            # Deployable zpkg repository (INDEX.txt + 35 .zpkg packages + SHA-256)
├── website\                               # Official os.zyreca.com website + icon + /repo/x86_64 static root
└── artifacts\
    ├── x86_64\
    │   ├── linux-7.3.7-universal\
    │   │   ├── vmlinuz-7.3.7-universal            # Compiled Linux 7.3.7 x86_64 kernel (~15 MB)
    │   │   ├── initramfs-7.3.7-universal.cpio.gz  # Stage-1 C init + 25 early boot modules
    │   │   ├── zyreca-os-7.3.7-x86_64-cli.iso     # ZyrecaOS 0.5 CLI Hybrid BIOS + UEFI Live ISO (387 MB)
    │   │   ├── zyreca-os-7.3.7-x86_64-desktop.iso # ZyrecaOS 0.5 Wayland Desktop ISO (404 MB)
    │   │   ├── zyreca-os-7.3.7-x86_64-live.iso    # Compatibility alias for CLI Live ISO
    │   │   ├── modules-7.3.7-universal.tar.zst    # All 6,082 stripped .ko drivers (~95 MB)
    │   │   ├── config-7.3.7-universal             # Kernel .config used for this build
    │   │   └── SHA256SUMS.txt                     # SHA-256 checksums for all build outputs
    │   ├── zyreca-userland\                       # Static musl binaries (22 verified entries in SHA256SUMS.txt)
    │   └── zyreca-firmware\                       # Laptop Wi-Fi/NIC/BT/i915 firmware + regulatory.db + WHENCE
    └── arm64\
        └── README.md                              # Placeholder for future ARM64 cross-compile build
```

---

## Current Baseline (`x86_64` — `ZyrecaOS 0.5` CLI & Wayland Desktop / `7.3.7-universal`)

- **OS Identity & Editions**: `ZyrecaOS 0.5` (`os.zyreca.com`) shipped as separate **CLI Edition** (`zyreca-os-7.3.7-x86_64-cli.iso`, `387 MB`, tagged `v0.5-cli` on `cli`/`main`) and **Wayland Desktop Edition** (`zyreca-os-7.3.7-x86_64-desktop.iso`, `404 MB`, on branch `desktop`).
- **Upstream Kernel Source**: Linux `7.3.7` (`3,217` built-in options, `6,082` loadable `.ko` hardware modules, `DEBUG_INFO_NONE=y`, `INSTALL_MOD_STRIP=1`)
- **Upstream Userland Base**: Static `musl` BusyBox `1.38.0` (`407` applets), dynamic `musl 1.2.5` + `OpenSSL 3.6.5` CLI & libs, `nano` `8.7.1`, `iw` `6.17`, `wpa_supplicant` `2.12` (WPA2/WPA3), `curl` `8.23.0` + CA certs, `dropbear` `2026.94` (SSH/SCP), `dosfstools` `4.2`, `e2fsprogs` `1.47.4`, `util-linux` `2.42.4`.
- **Signed Package Ecosystem (`zpkg` — `35` `.zpkg` packages `< 25 MiB` each + GitHub Release URL installs)**: Ed25519-signed `INDEX.txt.sig` verification (`openssl pkeyutl`), direct `zpkg install <http/https-url>` installer with `.sha256` verification & automatic dependency resolution (hosting large apps like **Chromium 136 Wayland** cleanly on GitHub Releases), in-place OS upgrader (`zyreca-upgrade`), system summary (`zyreca-info`), `zyreca-base` + `zyreca-kernel`, native C/C++ toolchain (`gcc 14.2.0`, `g++ 14.2.0`, `binutils 2.44`, `make 4.4.1`, `musl-dev`), `Python 3.13.2`, hardware/audio (`pciutils`, `usbutils`, `alsa-utils`, `ethtool`, `rfkill`), terminal/dev tools (`git 2.49.0` HTTPS, `tmux 3.5a`, `vim 9.1`, `bash 5.2`, `tree`, `unzip`, `rsync`, `htop`), and GUI stack (`wayland-base`, `zyreca-input-seat`, `gui-drm`, `mesa-dri`, `zyreca-fonts-cairo`, `pipewire`, `wlroots`, `foot`, `zyreca-desktop`).
- **Custom Wayland Desktop Stack**: `seatd 0.9.1` + `libudev-zero 1.0.3` + `libinput 1.27.1` + `Mesa 24.3.4` (`OpenGL ES 3.1` / `EGL` / `GBM`) + `PipeWire 1.2.7` + `wlroots 0.18.2` + `foot 1.20.2` + custom C `zyreca-wm`, `zyreca-bar`, `zyreca-dock`, `zyreca-launcher` (~**122 MB** idle desktop RAM in QEMU).
- **Custom Init & Service Manager (`PID 1`)**: Static `musl` C two-stage init (`stage1_init`, `init`, `osctl`, `zyreca-bios-boot`, `sudo`/`doas`) with `/etc/zyreca/services.conf`, `/var/log/<svc>.log` capture, `modalias` coldplug, Netlink `uevent` hotplug with `audio`/`video`/`input`/`wheel` device permissions, `zram` compressed swap, `ntpd` clock sync, and automatic Ethernet + saved Wi-Fi DHCP.
- **QEMU UEFI (`OVMF.fd`) & Real Hardware Verification**:
  - Desktop ISO & non-root GPT UEFI disk install verified end-to-end in VirtIO-GPU QEMU (`seatd` + `zyreca-wm` + `PipeWire` + `zyreca-bar` + `zyreca-dock` + `foot` + `zyreca-launcher`).
  - Also verified end-to-end `zyreca-install` onto GPT SSD booting standalone in both UEFI and Legacy BIOS with persistent `ext4` storage.

---

## Quick Start (Boot Archived Kernel in QEMU)

Run from PowerShell on Windows (requires WSL2 `Ubuntu-24.04` with `qemu-system-x86` and `ovmf` installed):

```powershell
# Boot ZyrecaOS Desktop Edition (Wayland GUI) in UEFI VirtIO-GPU
powershell -ExecutionPolicy Bypass -File G:\CustomOS-Research\scripts\boot-qemu.ps1 -Uefi -Desktop

# Boot ZyrecaOS CLI Edition in real UEFI (OVMF.fd) graphical window

# Boot Live ISO in Legacy BIOS graphical window
powershell -ExecutionPolicy Bypass -File G:\CustomOS-Research\scripts\boot-qemu.ps1 -Graphical

# Interactive serial terminal shell (type 'osctl status' or 'osctl poweroff')
powershell -ExecutionPolicy Bypass -File G:\CustomOS-Research\scripts\boot-qemu.ps1
```

To boot on a **real UEFI/BIOS laptop/PC** via USB:
1. Write `zyreca-os-7.3.7-x86_64-live.iso` to a USB drive using [write-usb.ps1](scripts/write-usb.ps1), **Rufus (DD Image mode)**, `dd`, or Ventoy.
2. Disable **Secure Boot** in UEFI/BIOS settings (needed until you sign the kernel/GRUB with a Machine Owner Key).
3. Boot from the USB drive — `Stage 1` probes USB/NVMe/AHCI/HID drivers, mounts the live `SquashFS`, and drops into `ZyrecaOS C PID 1`.

## Reproducing the Build from Scratch

See [docs\BUILD_GUIDE.md](docs/BUILD_GUIDE.md) for the exact step-by-step commands, or run scripts `01` through `04` inside WSL2 `Ubuntu-24.04`.
