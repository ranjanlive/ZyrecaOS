# ZyrecaOS (`os.zyreca.com`) Roadmap

## Phase 1: Universal Kernel & Bootable Shell (Completed)
- [x] Verified Linux `7.3.7` upstream source (`x86_64`)
- [x] Universal modular build (`6,082` `.ko` drivers, `3,217` built-ins)
- [x] Minimal BusyBox `initramfs` + Hybrid GRUB Live ISO + reproducible scripts & backup on `G:\CustomOS-Research`

## Phase 2: Full Hardware RootFS, Networking, Firmware & C PID 1 (Completed)
- [x] Add `grub-efi-amd64-bin` (`EFI/BOOT/BOOTX64.EFI`) hybrid UEFI boot + OVMF & physical laptop verification
- [x] Pack all `6,082` modules + static **musl BusyBox `1.38.0`** (`ZyrecaOS - os.zyreca.com`, `407` applets) into compressed **SquashFS + OverlayFS**
- [x] Implement two-stage static C `PID 1` (`stage1_init`, `init`, `osctl`) with `modalias` coldplug & Netlink `uevent` hotplug
- [x] Bundle laptop `linux-firmware` (Intel `iwlwifi`, Atheros, Realtek, Broadcom, MediaTek, `rtl_nic`, `i915`, `regulatory.db`) + static `wpa_supplicant` `2.12`, `iw` `6.17`, `curl` `8.23.0` (`OpenSSL 3.6.5`), `dropbear` `2026.94`, `zyreca-net`, `zyreca-wifi`

## Phase 3: Persistence, Installer & Lightweight Desktop
- [x] Build static disk & partition suite (`fdisk`, `sfdisk`, `partx`, `wipefs`, `blkid`, `lsblk`, `mkfs.ext4`/`e2fsck`/`resize2fs`, `mkfs.fat`/`fsck.fat`) + **`zyreca-part`** & **`zyreca-install`** (GPT + UEFI + Legacy BIOS + persistent `ext4` root boot + saved Wi-Fi carryover)
- [x] Upgrade C `PID 1` service supervisor (`/etc/zyreca/services.conf`, `/var/log/`, `osctl start/stop/restart/logs/reload`, `dropbear` SSH service, `ntpd`, `zram`, `zyreca-power`, `nano`, saved Wi-Fi auto-connect)
- [x] Add `zpkg` HTTPS package updater (`https://os.zyreca.com/repo/x86_64`), `.zpkg` builder (`scripts/build-zpkg.sh`), and starter repo (`htop`, `zyreca-tools`, `zyreca-fw-amdgpu`)
- [x] Multi-user accounts, optional blank/hashed passwords (`/etc/shadow`), static C `sudo`/`doas`, `zyreca-user`, and step-by-step account creation + `getty` login in `zyreca-install`
- [x] Add dynamic `musl 1.2.5` (`/lib/ld-musl-x86_64.so.1`, `libstdc++.so.6`, `libgcc_s.so.1`) + native `zpkg` dev suite (`gcc 14.2.0`, `g++ 14.2.0`, `binutils 2.44`, `make 4.4.1`, `musl-dev` + `Linux 7.3.7` UAPI headers, `python3 3.13.2` with `pip3`/`venv`/`ssl`)
- [x] Upgrade CLI & tooling (`ZyrecaOS 0.5`): `zyreca-upgrade` (`zyreca-base` + `zyreca-kernel` OTA & live-to-SSD), `zyreca-info`, Ed25519-signed `zpkg update` (`INDEX.txt.sig`), BusyBox ash history/colors, `apk2zpkg`, hardware/audio (`pciutils`, `usbutils`, `alsa-utils`, `ethtool`, `rfkill`), and dev utilities (`git` HTTPS, `tmux`, `vim`, `bash`, `tree`, `unzip`, `rsync`)
- [x] Add `PipeWire 1.2.7` audio, `Mesa 24.3.4` (`OpenGL ES 3.1` / `EGL` / `GBM`), `seatd 0.9.1`, `wlroots 0.18.2`, `foot 1.20.2`, and custom C Wayland compositor (`zyreca-wm`) + `zyreca-bar` / `zyreca-dock` / `zyreca-launcher` desktop UI
- [x] Idle Desktop RAM verified at **122 MB** in UEFI VirtIO-GPU QEMU (separate CLI `387 MB` and Desktop `404 MB` ISOs)
- [x] Add direct `zpkg install <https-url>` package installation (`.sha256` verified) + standalone native Wayland **Chromium (`136.0.7103.113`)** `.zpkg` builder (`scripts/17-build-chromium-zpkg.sh`) for GitHub Releases + `Browser` entry in `zyreca-launcher`

## Phase 4: ARM64 (`aarch64`) Expansion
- [ ] Install `gcc-aarch64-linux-gnu` cross-compiler in WSL2
- [ ] Configure & compile `ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-` universal kernel
- [ ] Store outputs under `G:\CustomOS-Research\artifacts\arm64\`
