#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
BB_VER="1.38.0"
BB_TAR="${1:-/mnt/g/CustomOS-Research/source/busybox/busybox-$BB_VER.tar.bz2}"
OUT_DIR="${2:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"
UAPI="$WORK/musl_uapi"

mkdir -p "$WORK/busybox_src" "$UAPI" "$OUT_DIR"
rm -rf "$UAPI"/*
ln -s /usr/include/linux "$UAPI/linux"
ln -s /usr/include/asm-generic "$UAPI/asm-generic"
ln -s /usr/include/x86_64-linux-gnu/asm "$UAPI/asm"
ln -s /usr/include/mtd "$UAPI/mtd"

rm -rf "$WORK/busybox_src/busybox-$BB_VER"
tar -xf "$BB_TAR" -C "$WORK/busybox_src"
cd "$WORK/busybox_src/busybox-$BB_VER"

python3 - << 'PY'
import pathlib
p = pathlib.Path("libbb/messages.c")
txt = p.read_text()
old = '#ifndef BB_EXTRA_VERSION\n#define BB_EXTRA_VERSION " ("AUTOCONF_TIMESTAMP")"\n#endif'
new = '#ifndef BB_EXTRA_VERSION\n#define BB_EXTRA_VERSION " (ZyrecaOS - os.zyreca.com)"\n#endif'
assert old in txt, "BB_EXTRA_VERSION marker not found"
p.write_text(txt.replace(old, new, 1))
PY

make defconfig
sed -i 's/^# CONFIG_STATIC is not set$/CONFIG_STATIC=y/' .config
sed -i 's/^CONFIG_TC=y$/# CONFIG_TC is not set/' .config
sed -i 's/^CONFIG_SHA1_HWACCEL=y$/# CONFIG_SHA1_HWACCEL is not set/' .config
sed -i 's/^CONFIG_SHA256_HWACCEL=y$/# CONFIG_SHA256_HWACCEL is not set/' .config
sed -i 's/^CONFIG_MODPROBE_SMALL=y$/# CONFIG_MODPROBE_SMALL is not set/' .config
make olddefconfig >/dev/null 2>&1 || (yes "" | make oldconfig >/dev/null || true)
for opt in CONFIG_INSMOD CONFIG_RMMOD CONFIG_LSMOD CONFIG_MODPROBE CONFIG_MODINFO CONFIG_DEPMOD CONFIG_FEATURE_MODUTILS_ALIAS CONFIG_FEATURE_MODUTILS_SYMBOLS CONFIG_FEATURE_MODPROBE_BLACKLIST CONFIG_RFKILL; do
  sed -i "s/^# $opt is not set$/$opt=y/" .config
done
make olddefconfig >/dev/null 2>&1 || (yes "" | make oldconfig >/dev/null || true)

make -j"$(nproc)" CC=musl-gcc HOSTCC=gcc EXTRA_CFLAGS="-idirafter $UAPI"
strip busybox

cp busybox "$OUT_DIR/busybox"
cp .config "$OUT_DIR/busybox.config"
(cd "$OUT_DIR" && sha256sum busybox busybox.config > SHA256SUMS.txt)
echo "=== Built Zyreca OS static BusyBox $BB_VER ==="
ls -lh "$OUT_DIR/busybox"
