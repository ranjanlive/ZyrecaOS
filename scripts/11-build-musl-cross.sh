#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_DEV="${1:-/mnt/g/CustomOS-Research/source/dev}"
XTOOLS="${2:-$WORK/xtools}"
MCM="$WORK/musl-cross-make"

BINUTILS_VER="2.44"
GCC_VER="14.2.0"
MUSL_VER="1.2.5"
GMP_VER="6.3.0"
MPFR_VER="4.2.2"
MPC_VER="1.3.1"
LINUX_HDR_VER="headers-4.19.88-2"

mkdir -p "$SRC_DEV" "$XTOOLS"

if [ ! -d "$MCM/.git" ]; then
  rm -rf "$MCM"
  git clone --depth 1 https://github.com/richfelker/musl-cross-make.git "$MCM"
fi

dl_verify() {
  local fname="$1"
  local url="$2"
  local sha_file="$MCM/hashes/${fname}.sha1"
  if [ ! -f "$SRC_DEV/$fname" ]; then
    echo "Downloading $fname ..."
    curl -fL --connect-timeout 15 -o "$SRC_DEV/${fname}.part" "$url"
    mv "$SRC_DEV/${fname}.part" "$SRC_DEV/$fname"
  fi
  if [ -f "$sha_file" ]; then
    (cd "$SRC_DEV" && sha1sum -c "$sha_file")
  fi
}

echo "=== 1/4 Fetching & verifying upstream toolchain sources into $SRC_DEV ==="
dl_verify "musl-${MUSL_VER}.tar.gz" "https://distfiles.alpinelinux.org/distfiles/v3.21/musl-${MUSL_VER}.tar.gz"
dl_verify "binutils-${BINUTILS_VER}.tar.gz" "https://ftpmirror.gnu.org/gnu/binutils/binutils-${BINUTILS_VER}.tar.gz"
dl_verify "gcc-${GCC_VER}.tar.xz" "https://ftpmirror.gnu.org/gnu/gcc/gcc-${GCC_VER}/gcc-${GCC_VER}.tar.xz"
dl_verify "gmp-${GMP_VER}.tar.xz" "https://ftpmirror.gnu.org/gnu/gmp/gmp-${GMP_VER}.tar.xz"
dl_verify "mpfr-${MPFR_VER}.tar.xz" "https://ftpmirror.gnu.org/gnu/mpfr/mpfr-${MPFR_VER}.tar.xz"
dl_verify "mpc-${MPC_VER}.tar.gz" "https://ftpmirror.gnu.org/gnu/mpc/mpc-${MPC_VER}.tar.gz"
dl_verify "linux-${LINUX_HDR_VER}.tar.xz" "https://ftp.barfooze.de/pub/sabotage/tarballs/linux-${LINUX_HDR_VER}.tar.xz"

if [ ! -f "$SRC_DEV/config.sub" ]; then
  if [ -f /usr/share/misc/config.sub ]; then
    cp /usr/share/misc/config.sub "$SRC_DEV/config.sub"
  else
    tar -xOf "$SRC_DEV/gcc-${GCC_VER}.tar.xz" "gcc-${GCC_VER}/config.sub" > "$SRC_DEV/config.sub"
  fi
fi

(cd "$SRC_DEV" && sha256sum *.tar.* > SHA256SUMS.txt)

echo "=== 2/4 Configuring musl-cross-make (x86_64-linux-musl, gcc $GCC_VER, musl $MUSL_VER) ==="
cat > "$MCM/config.mak" << EOF
TARGET = x86_64-linux-musl
BINUTILS_VER = $BINUTILS_VER
GCC_VER = $GCC_VER
MUSL_VER = $MUSL_VER
GMP_VER = $GMP_VER
MPFR_VER = $MPFR_VER
MPC_VER = $MPC_VER
LINUX_VER = $LINUX_HDR_VER
SOURCES = $SRC_DEV
OUTPUT = $XTOOLS
COMMON_CONFIG += CFLAGS="-g0 -Os" CXXFLAGS="-g0 -Os" LDFLAGS="-s" --disable-nls
GCC_CONFIG += --enable-languages=c,c++ --disable-libquadmath --disable-decimal-float --disable-libitm --disable-fixed-point --disable-lto
EOF

echo "=== 3/4 Building x86_64-linux-musl cross-compiler & dynamic musl sysroot ==="
if [ "${FORCE:-0}" = "1" ] || [ ! -x "$XTOOLS/bin/x86_64-linux-musl-g++" ]; then
  rm -rf "$MCM/build/local"
  make -C "$MCM" -j"$(nproc)"
  make -C "$MCM" install
fi

# Refresh target UAPI headers with ZyrecaOS's genuine Linux 7.3.7 headers if kernel source exists
if [ -f "$WORK/linux-7.3.7/Makefile" ]; then
  echo "Installing genuine Linux 7.3.7 UAPI headers into xtools sysroot..."
  HDR_TMP=$(mktemp -d)
  make -C "$WORK/linux-7.3.7" ARCH=x86 INSTALL_HDR_PATH="$HDR_TMP" headers_install >/dev/null
  cp -a "$HDR_TMP/include/." "$XTOOLS/x86_64-linux-musl/include/"
  rm -rf "$HDR_TMP"
fi

echo "=== 4/4 Smoke-testing cross-compiler (C + C++ dynamic ELF -> /lib/ld-musl-x86_64.so.1) ==="
TMPD=$(mktemp -d)
trap 'rm -rf "$TMPD"' EXIT
cat > "$TMPD/t.c" << 'EOF'
#include <stdio.h>
int main(void) { puts("hello musl c"); return 0; }
EOF
cat > "$TMPD/t.cpp" << 'EOF'
#include <iostream>
#include <vector>
int main() { std::vector<int> v = {1,2,3}; std::cout << "hello cpp size=" << v.size() << "\n"; return 0; }
EOF
"$XTOOLS/bin/x86_64-linux-musl-gcc" -Os "$TMPD/t.c" -o "$TMPD/tc"
"$XTOOLS/bin/x86_64-linux-musl-g++" -Os "$TMPD/t.cpp" -o "$TMPD/tcpp"
readelf -l "$TMPD/tc" | grep interpreter
readelf -l "$TMPD/tcpp" | grep interpreter
ls -lh "$XTOOLS/x86_64-linux-musl/lib/libc.so" "$XTOOLS/x86_64-linux-musl/lib/libstdc++.so.6" "$XTOOLS/x86_64-linux-musl/lib/libgcc_s.so.1"
echo "Cross-toolchain build complete: $XTOOLS"
