#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_DIR="${1:-/mnt/g/CustomOS-Research/source/disk}"
OUT_BIN="${2:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"

BLD="$WORK/disk_build"
SYS="$WORK/musl_sysroot"
UAPI="$WORK/musl_uapi"

mkdir -p "$BLD" "$SYS" "$UAPI" "$OUT_BIN"
rm -rf "$UAPI"/*
ln -s /usr/include/linux "$UAPI/linux"
ln -s /usr/include/asm-generic "$UAPI/asm-generic"
ln -s /usr/include/x86_64-linux-gnu/asm "$UAPI/asm"
ln -s /usr/include/mtd "$UAPI/mtd"

if [ "${FORCE:-0}" = "1" ] || [ ! -x "$OUT_BIN/mkfs.fat" ] || [ ! -x "$OUT_BIN/mke2fs" ]; then
  echo "=== 1/3 Building static dosfstools-4.2 ==="
  rm -rf "$BLD/dosfstools-4.2"
  tar -xf "$SRC_DIR/dosfstools-4.2.tar.gz" -C "$BLD"
  (
    cd "$BLD/dosfstools-4.2"
    CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os" LDFLAGS="-static" \
      ./configure --prefix="$SYS" --without-udev --disable-shared
    make -j"$(nproc)" LDFLAGS="-static"
    strip src/mkfs.fat src/fsck.fat
    cp src/mkfs.fat src/fsck.fat "$OUT_BIN/"
  )

  echo "=== 2/3 Building static e2fsprogs-1.47.4 ==="
  rm -rf "$BLD/e2fsprogs-1.47.4"
  tar -xf "$SRC_DIR/e2fsprogs-1.47.4.tar.gz" -C "$BLD"
  (
    cd "$BLD/e2fsprogs-1.47.4"
    CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os -std=gnu11" LDFLAGS="-static" \
      ./configure --prefix="$SYS" --disable-elf-shlibs --disable-bsd-shlibs \
      --disable-nls --disable-uuidd --disable-fsck --disable-defrag --disable-e2initrd-helper
    make -j"$(nproc)"
    strip misc/mke2fs e2fsck/e2fsck misc/tune2fs resize/resize2fs
    cp misc/mke2fs e2fsck/e2fsck misc/tune2fs resize/resize2fs "$OUT_BIN/"
  )
else
  echo "=== Reusing compiled dosfstools and e2fsprogs in $OUT_BIN ==="
fi

echo "=== 3/3 Building static util-linux-2.42.4 (fdisk, sfdisk, partx, wipefs, blkid, lsblk) ==="
rm -rf "$BLD/util-linux-2.42.4"
tar -xf "$SRC_DIR/util-linux-2.42.4.tar.xz" -C "$BLD"
(
  cd "$BLD/util-linux-2.42.4"
  sed -i 's/build_cfdisk=yes/build_cfdisk=no/g' configure
  CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os" \
    ./configure --prefix="$SYS" --disable-shared --enable-static \
    --disable-all-programs --enable-libblkid --enable-libmount --enable-libfdisk --enable-libuuid --enable-libsmartcols \
    --enable-fdisks --enable-wipefs --enable-blkid --enable-lsblk --enable-partx \
    --without-ncurses --without-tinfo --without-udev --without-systemd --without-python --without-libz --without-readline
  make -j"$(nproc)" LDFLAGS="-all-static" fdisk sfdisk blkid partx wipefs lsblk
  for t in fdisk sfdisk blkid partx wipefs lsblk; do
    strip "$t"
    cp "$t" "$OUT_BIN/$t"
  done
)

echo "=== Verifying statically linked binaries ==="
file "$OUT_BIN"/mkfs.fat "$OUT_BIN"/fsck.fat "$OUT_BIN"/mke2fs "$OUT_BIN"/e2fsck "$OUT_BIN"/tune2fs "$OUT_BIN"/resize2fs "$OUT_BIN"/fdisk "$OUT_BIN"/sfdisk "$OUT_BIN"/partx "$OUT_BIN"/wipefs "$OUT_BIN"/blkid "$OUT_BIN"/lsblk
ls -lh "$OUT_BIN"/mkfs.fat "$OUT_BIN"/mke2fs "$OUT_BIN"/fdisk "$OUT_BIN"/sfdisk "$OUT_BIN"/partx "$OUT_BIN"/wipefs "$OUT_BIN"/blkid "$OUT_BIN"/lsblk
