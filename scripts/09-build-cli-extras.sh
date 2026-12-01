#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_DIR="${1:-/mnt/g/CustomOS-Research/source/tools}"
OUT_BIN="${2:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"

BLD="$WORK/extras_build"
SYS="$WORK/musl_sysroot"
UAPI="$WORK/musl_uapi"

mkdir -p "$SRC_DIR" "$BLD" "$SYS" "$UAPI" "$OUT_BIN"
rm -rf "$UAPI"/*
ln -s /usr/include/linux "$UAPI/linux"
ln -s /usr/include/asm-generic "$UAPI/asm-generic"
ln -s /usr/include/x86_64-linux-gnu/asm "$UAPI/asm"
ln -s /usr/include/mtd "$UAPI/mtd"

cd "$SRC_DIR"
[ -f ncurses-6.6.tar.gz ] || curl -fL --connect-timeout 15 -O "https://ftp.gnu.org/gnu/ncurses/ncurses-6.6.tar.gz"
[ -f nano-8.7.1.tar.xz ] || curl -fL --connect-timeout 15 -O "https://www.nano-editor.org/dist/v8/nano-8.7.1.tar.xz"
sha256sum ncurses-6.6.tar.gz nano-8.7.1.tar.xz > SHA256SUMS.txt

if [ "${FORCE:-0}" = "1" ] || [ ! -f "$SYS/lib/libncursesw.a" ]; then
  echo "=== 1/2 Building static ncurses-6.6 ==="
  rm -rf "$BLD/ncurses-6.6"
  tar -xf "$SRC_DIR/ncurses-6.6.tar.gz" -C "$BLD"
  (
    cd "$BLD/ncurses-6.6"
    CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os" \
      ./configure --prefix="$SYS" \
      --without-shared --with-normal --without-debug \
      --without-cxx --without-cxx-binding --without-ada \
      --without-progs --without-tests --without-manpages \
      --enable-widec --with-fallbacks="linux,vt100,xterm,xterm-256color"
    make -j"$(nproc)"
    make install
  )
else
  echo "=== Reusing cached libncursesw.a in $SYS ==="
fi

echo "=== 2/2 Building static nano-8.7.1 ==="
rm -rf "$BLD/nano-8.7.1"
tar -xf "$SRC_DIR/nano-8.7.1.tar.xz" -C "$BLD"
(
  cd "$BLD/nano-8.7.1"
  CC="musl-gcc -idirafter $UAPI" \
  CFLAGS="-Os -I$SYS/include -I$SYS/include/ncursesw" \
  LDFLAGS="-static -L$SYS/lib" \
  NCURSESW_CFLAGS="-I$SYS/include/ncursesw" \
  NCURSESW_LIBS="-lncursesw" \
  ./configure --prefix="$SYS" --disable-nls --disable-speller --disable-libmagic --enable-utf8
  make -j"$(nproc)" LDFLAGS="-static -L$SYS/lib"
  strip src/nano
  cp src/nano "$OUT_BIN/nano"
)

file "$OUT_BIN/nano"
ls -lh "$OUT_BIN/nano"
