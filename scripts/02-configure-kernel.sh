#!/usr/bin/env bash
set -euo pipefail

SRC_TAR="${1:-/mnt/g/CustomOS-Research/source/linux-7.3.7/linux-7.3.7.tar.xz}"
WORK="${WORK:-$HOME/linux-os}"
KSRC="$WORK/linux-7.3.7"
KBUILD="$WORK/build"

mkdir -p "$WORK" "$KBUILD"

if [ ! -d "$KSRC" ]; then
  echo "=== Extracting $SRC_TAR to fast ext4 ($WORK) ==="
  tar -xf "$SRC_TAR" -C "$WORK"
fi

if [ ! -f "$KBUILD/.config" ]; then
  echo "=== Fetching Ubuntu generic x86_64 kernel config baseline ==="
  rm -rf "$WORK/ubucfg"
  mkdir -p "$WORK/ubucfg"
  (
    cd "$WORK/ubucfg"
    apt-get download linux-modules-6.8.0-151-generic
    dpkg-deb -x linux-modules-6.8.0-151-generic*.deb extracted
    cp extracted/boot/config-6.8.0-151-generic "$KBUILD/.config"
  )
  rm -rf "$WORK/ubucfg"
fi

echo "=== Applying universal modular build settings for Linux 7.3.7 ==="
cd "$KSRC"
./scripts/config --file "$KBUILD/.config" \
  --disable DEBUG_INFO \
  --disable DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT \
  --disable DEBUG_INFO_DWARF4 \
  --disable DEBUG_INFO_DWARF5 \
  --disable DEBUG_INFO_BTF \
  --enable DEBUG_INFO_NONE \
  --disable WERROR \
  --disable KVM_WERROR \
  --set-str SYSTEM_TRUSTED_KEYS "" \
  --set-str SYSTEM_REVOCATION_KEYS "" \
  --disable MODULE_SIG_ALL \
  --disable MODULE_SIG \
  --set-str LOCALVERSION "-universal" \
  --enable BLK_DEV_INITRD \
  --enable DEVTMPFS \
  --enable DEVTMPFS_MOUNT \
  --enable SERIAL_8250 \
  --enable SERIAL_8250_CONSOLE \
  --enable VIRTIO_PCI \
  --enable VIRTIO_BLK \
  --enable VIRTIO_NET \
  --enable EXT4_FS \
  --enable VFAT_FS \
  --enable DRM_SIMPLEDRM

make O="$KBUILD" olddefconfig

echo "Configured modules (=m): $(grep -c '=m$' "$KBUILD/.config" || true)"
echo "Built-in options (=y):   $(grep -c '=y$' "$KBUILD/.config" || true)"
