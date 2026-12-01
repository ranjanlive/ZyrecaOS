# Reproducible Kernel & Minimal OS Build Guide (`Linux 7.3.7-universal`)

This document records every step used to download, verify, configure, compile, package, and boot-test our universal `x86_64` Linux `7.3.7` kernel on Windows via **WSL2 (`Ubuntu-24.04`)** so the entire process can be reproduced or modified anytime in the future.

---

## Prerequisites

- Windows 10/11 (x64) with **WSL2 (`Ubuntu-24.04`)**
- At least **20 GB free disk space** inside WSL2 (`ext4`) for fast compilation

> **Important Lesson Learned (NTFS vs `ext4`)**:
> Extracting or compiling the ~96,000-file Linux kernel tree directly on `/mnt/d/` (Windows NTFS over WSL2 9P) is **5–10× slower** and Windows `tar.exe` fails on ~102 Linux symlinks without Developer Mode/Admin.
> Always store long-term backups on NTFS (`G:\`) as `.tar.xz` / `.tar.zst` archives, and **extract & compile inside WSL2's native `ext4` filesystem (`~/linux-os/`)**.

---

## Step 1: Download & Verify Official Kernel Source

From PowerShell (or `curl` in Linux):

```powershell
curl.exe -L --fail -o linux-7.3.7.tar.xz https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.7.tar.xz
Get-FileHash linux-7.3.7.tar.xz -Algorithm SHA256
```

Official `kernel.org` SHA-256 (`https://cdn.kernel.org/pub/linux/kernel/v7.x/sha256sums.asc`):

```text
c4cbb90c12f90d59e49320b9ab0b5e7b7de0c15dd56ede5bc0c81ba16b30e59d  linux-7.3.7.tar.xz
```

*(Backed up in `G:\CustomOS-Research\source\linux-7.3.7\linux-7.3.7.tar.xz`.)*

---

## Step 2: Install Build Toolchain in WSL2

Run `scripts/01-install-toolchain.sh` (or as root inside WSL2):

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential bc flex bison dwarves libelf-dev libssl-dev libncurses-dev \
  xz-utils zstd cpio xorriso grub-pc-bin grub-efi-amd64-bin ovmf \
  squashfs-tools dosfstools mtools musl-tools busybox-static qemu-system-x86
```

---

## Step 3: Extract Source onto Fast `ext4` Workspace

```bash
mkdir -p ~/linux-os
tar -xf /mnt/g/CustomOS-Research/source/linux-7.3.7/linux-7.3.7.tar.xz -C ~/linux-os
```

---

## Step 4: Configure Universal Modular `x86_64` Kernel

Rather than `allyesconfig` (which bakes drivers directly into `vmlinuz` and breaks bootloader limits) or `defconfig` (which omits most laptop Wi-Fi/GPU/storage drivers), we start from **Ubuntu's official generic `x86_64` kernel config** and upgrade it to `Linux 7.3.7` via `make olddefconfig`.

Why we apply these specific `./scripts/config` tweaks:
1. `--disable DEBUG_INFO*` + `--enable DEBUG_INFO_NONE`: Avoids generating 15+ GB of DWARF debug symbols and halves compile/link time while preserving **100% of runtime drivers**.
2. `--set-str SYSTEM_TRUSTED_KEYS ""` + `--disable MODULE_SIG`: Removes Canonical's internal `.pem` signing key requirement when compiling upstream `kernel.org` sources.
3. `--disable WERROR` + `--disable KVM_WERROR`: Prevents minor compiler warnings on newer GCC versions from aborting the build.
4. `--set-str LOCALVERSION "-universal"`: Tags `uname -r` cleanly as `7.3.7-universal`.
5. Ensure `BLK_DEV_INITRD`, `DEVTMPFS`, `SERIAL_8250_CONSOLE`, `VIRTIO_*`, `EXT4_FS`, `VFAT_FS`, and `DRM_SIMPLEDRM` are enabled so the kernel boots seamlessly in QEMU and on physical PCs.

See `scripts/02-configure-kernel.sh` (or reuse `artifacts/x86_64/linux-7.3.7-universal/config-7.3.7-universal` directly as `~/linux-os/build/.config` + `make olddefconfig`!).

---

## Step 5: Compile `bzImage` & Strip Loadable Modules

Run `scripts/03-build-kernel.sh`:

```bash
make -j$(nproc) O=~/linux-os/build bzImage modules
make O=~/linux-os/build INSTALL_MOD_PATH=~/linux-os/rootfs_mods INSTALL_MOD_STRIP=1 modules_install
```

- `bzImage` output: `~/linux-os/build/arch/x86/boot/bzImage` (`~14.1 MB`)
- Stripped modules (`6,082` `.ko` files): `~/linux-os/rootfs_mods/lib/modules/7.3.7-universal` (`~514 MB` uncompressed, `~94 MB` when compressed with `zstd -T0 -9`)

---

## Step 6: Build Pure Upstream Userland, C `PID 1`, SquashFS & Hybrid UEFI ISO (`ZyrecaOS 0.4`)

1. Run `scripts/05-build-busybox.sh` to compile upstream `busybox-1.38.0` statically against `musl` (`~1.2 MB`, `407` applets, branded `ZyrecaOS - os.zyreca.com` with zero distro-host strings).
2. Run `scripts/06-build-network-userland.sh` to compile static `zlib`, `libnl`, `OpenSSL 3.6.5`, `iw`, `wpa_supplicant` `2.12`, `dropbear` `2026.94`, and `curl` `8.23.0` (plus `regulatory.db`).
3. Run `scripts/07-fetch-firmware.sh` to populate laptop Wi-Fi/NIC/Bluetooth/i915 firmware blobs and `WHENCE` metadata.
4. Run `scripts/08-build-disk-tools.sh` to compile static `dosfstools`, `e2fsprogs`, and `util-linux` (`fdisk`, `sfdisk`, `partx`, `wipefs`, `blkid`, `lsblk`).
5. Run `scripts/09-build-cli-extras.sh` to compile static `ncurses-6.6` and `nano-8.7.1`.
6. Run `scripts/10-build-zpkg-repo.sh` to compile static `htop-3.5.3` (`musl` + `ncursesw`) and build starter `.zpkg` packages (`htop`, `zyreca-tools`, `zyreca-fw-amdgpu`) into `repo/x86_64/` via `scripts/build-zpkg.sh` (see `docs/ZPKG_GUIDE.md`).
7. Run `scripts/04-build-initramfs-and-iso.sh`:
   - Compiles static `musl` binaries from `src/init/` (`stage1_init`, `init`, `osctl`, `zyreca-bios-boot`) using `musl-gcc -static -Os`.
   - Builds the Stage-2 root filesystem (`BusyBox 1.38.0`, `nano`, `zpkg` + `/etc/zpkg/repo.conf`, `zyreca-*` tools, `/etc/zyreca/services.conf`, `/etc/os-release`, standalone GRUB `BOOTX64.EFI` / `boot.img` / `core.img`, firmware with `WHENCE` symlinks, and all `6,082` kernel modules) and compresses it into `live/filesystem.squashfs` (`zstd`).
   - Builds the Stage-1 `initramfs.cpio.gz` (`stage1_init` as `/init`, `25` dependency-resolved early modules, plus fallback `/sbin/init`).
   - Generates `zyreca-os-7.3.7-x86_64-live.iso` (Hybrid BIOS + UEFI) and smoke-tests boot inside `qemu-system-x86_64`.

---

## How to Reuse the Already-Compiled Kernel Without Recompiling

If you are building a new root filesystem (e.g., Alpine `musl` rootfs, custom Rust init + Wayland desktop, or a disk image):
1. Use `artifacts/x86_64/linux-7.3.7-universal/vmlinuz-7.3.7-universal` as your `/boot/vmlinuz`.
2. Extract `artifacts/x86_64/linux-7.3.7-universal/modules-7.3.7-universal.tar.zst` into your rootfs `/` (creates `/lib/modules/7.3.7-universal/...`):
   ```bash
   tar --zstd -xf modules-7.3.7-universal.tar.zst -C /path/to/your/rootfs/
   ```
3. Run `depmod -b /path/to/your/rootfs 7.3.7-universal`.
