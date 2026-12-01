#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
KSRC="$WORK/linux-7.3.7"
KBUILD="$WORK/build"
MODS="$WORK/rootfs_mods"

cd "$KSRC"
echo "=== Compiling bzImage and modules using $(nproc) threads ==="
make -j"$(nproc)" O="$KBUILD" bzImage modules

echo "=== Installing stripped kernel modules to $MODS ==="
rm -rf "$MODS"
make O="$KBUILD" INSTALL_MOD_PATH="$MODS" INSTALL_MOD_STRIP=1 modules_install

ls -lh "$KBUILD/arch/x86/boot/bzImage"
du -sh "$MODS/lib/modules/"*
