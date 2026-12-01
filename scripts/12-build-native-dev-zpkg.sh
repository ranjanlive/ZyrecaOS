#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_DEV="${1:-/mnt/g/CustomOS-Research/source/dev}"
XTOOLS="${2:-$WORK/xtools}"
REPO_DIR="${3:-/mnt/g/CustomOS-Research/repo/x86_64}"
USERLAND="${4:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"
MCM="$WORK/musl-cross-make"
NATIVE_OUT="$WORK/native_tools"
GCC_VER="14.2.0"

[ -x "$XTOOLS/bin/x86_64-linux-musl-gcc" ] || { echo "Run scripts/11-build-musl-cross.sh first!"; exit 1; }
export PATH="$XTOOLS/bin:$PATH"
mkdir -p "$SRC_DEV" "$REPO_DIR/packages" "$USERLAND/dynlibs"

MAKE_VER="4.4.1"
MAKE_TAR="make-${MAKE_VER}.tar.gz"
if [ ! -f "$SRC_DEV/$MAKE_TAR" ]; then
  echo "Downloading $MAKE_TAR ..."
  curl -fL --connect-timeout 15 -o "$SRC_DEV/${MAKE_TAR}.part" \
    "https://ftpmirror.gnu.org/gnu/make/${MAKE_TAR}"
  mv "$SRC_DEV/${MAKE_TAR}.part" "$SRC_DEV/$MAKE_TAR"
fi
(cd "$SRC_DEV" && sha256sum *.tar.* > SHA256SUMS.txt)

echo "=== 1/4 Building native x86_64-linux-musl toolchain (runs inside ZyrecaOS) ==="
if [ "${FORCE:-0}" = "1" ] || [ ! -x "$NATIVE_OUT/bin/gcc" ]; then
  rm -rf "$MCM/build/x86_64-linux-musl" "$NATIVE_OUT"
  PATH="$XTOOLS/bin:$PATH" make -C "$MCM" NATIVE=1 -j"$(nproc)" OUTPUT="$NATIVE_OUT" \
    COMMON_CONFIG='CFLAGS="-g0 -Os" CXXFLAGS="-g0 -Os" LDFLAGS="-s" --disable-nls' \
    GCC_CONFIG='--enable-languages=c,c++ --disable-libquadmath --disable-decimal-float --disable-libitm --disable-fixed-point --disable-lto --disable-libsanitizer'
  PATH="$XTOOLS/bin:$PATH" make -C "$MCM" NATIVE=1 install OUTPUT="$NATIVE_OUT" \
    COMMON_CONFIG='CFLAGS="-g0 -Os" CXXFLAGS="-g0 -Os" LDFLAGS="-s" --disable-nls' \
    GCC_CONFIG='--enable-languages=c,c++ --disable-libquadmath --disable-decimal-float --disable-libitm --disable-fixed-point --disable-lto --disable-libsanitizer'
fi

echo "=== 2/4 Building GNU Make $MAKE_VER (native ZyrecaOS ELF) ==="
MAKE_BLD="$WORK/make_build"
rm -rf "$MAKE_BLD"
mkdir -p "$MAKE_BLD"
tar -xf "$SRC_DEV/$MAKE_TAR" -C "$MAKE_BLD"
(
  cd "$MAKE_BLD/make-$MAKE_VER"
  PATH="$XTOOLS/bin:$PATH" \
  CC=x86_64-linux-musl-gcc \
  CFLAGS="-Os" \
  LDFLAGS="-s" \
  ./configure --host=x86_64-linux-musl --prefix=/usr --without-guile --disable-nls
  make -j"$(nproc)"
  mkdir -p "$MAKE_BLD/stage/usr/bin"
  cp make "$MAKE_BLD/stage/usr/bin/make"
  "$XTOOLS/bin/x86_64-linux-musl-strip" --strip-unneeded "$MAKE_BLD/stage/usr/bin/make"
)

echo "=== 3/4 Exporting dynamic musl + libstdc++ runtime to userland & zpkg ==="
STRIP="$XTOOLS/bin/x86_64-linux-musl-strip"

# Save clean runtime copies for Base OS ISO (04-build-initramfs-and-iso.sh)
cp -L "$NATIVE_OUT/lib/libc.so" "$USERLAND/dynlibs/libc.so"
cp -L "$NATIVE_OUT/lib/libgcc_s.so.1" "$USERLAND/dynlibs/libgcc_s.so.1"
cp -L "$NATIVE_OUT/lib/libstdc++.so.6.0.33" "$USERLAND/dynlibs/libstdc++.so.6.0.33"
"$STRIP" --strip-unneeded "$USERLAND/dynlibs/libgcc_s.so.1" "$USERLAND/dynlibs/libstdc++.so.6.0.33" 2>/dev/null || true

build_pkg() {
  local name="$1" ver="$2" st="$3" desc="$4" deps="$5"
  rm -f "$REPO_DIR/packages/${name}-"*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh "$name" "$ver" "$st" "$desc" "$deps" "$REPO_DIR"
  rm -rf "$st"
}

# 3a. musl-libc
ST=$(mktemp -d)
mkdir -p "$ST/lib" "$ST/usr/lib" "$ST/bin" "$ST/etc"
cp -L "$NATIVE_OUT/lib/libc.so" "$ST/usr/lib/libc.so"
chmod 755 "$ST/usr/lib/libc.so"
ln -sf /usr/lib/libc.so "$ST/lib/ld-musl-x86_64.so.1"
ln -sf /lib/ld-musl-x86_64.so.1 "$ST/bin/ldd"
cat > "$ST/etc/ld-musl-x86_64.path" << 'EOF'
/lib
/usr/lib
EOF
build_pkg "musl-libc" "1.2.5" "$ST" "Dynamic musl 1.2.5 C runtime & ld-musl loader" ""

# 3b. libstdc++ (includes libgcc_s + libstdc++ + libatomic shared libs)
ST=$(mktemp -d)
mkdir -p "$ST/usr/lib"
cp -L "$NATIVE_OUT/lib/libgcc_s.so.1" "$ST/usr/lib/libgcc_s.so.1"
cp -L "$NATIVE_OUT/lib/libstdc++.so.6.0.33" "$ST/usr/lib/libstdc++.so.6.0.33"
[ -f "$NATIVE_OUT/lib/libatomic.so.1.2.0" ] && cp -L "$NATIVE_OUT/lib/libatomic.so.1.2.0" "$ST/usr/lib/libatomic.so.1.2.0"
"$STRIP" --strip-unneeded "$ST/usr/lib/"*.so* 2>/dev/null || true
ln -sf libgcc_s.so.1 "$ST/usr/lib/libgcc_s.so"
ln -sf libstdc++.so.6.0.33 "$ST/usr/lib/libstdc++.so.6"
ln -sf libstdc++.so.6.0.33 "$ST/usr/lib/libstdc++.so"
if [ -f "$ST/usr/lib/libatomic.so.1.2.0" ]; then
  ln -sf libatomic.so.1.2.0 "$ST/usr/lib/libatomic.so.1"
  ln -sf libatomic.so.1.2.0 "$ST/usr/lib/libatomic.so"
fi
build_pkg "libstdc++" "14.2.0" "$ST" "GCC 14.2.0 shared C++ & libgcc runtime libraries" "musl-libc"

# 3c. musl-dev (headers + Linux 7.3.7 UAPI + static crt/archives)
ST=$(mktemp -d)
mkdir -p "$ST/usr/include" "$ST/usr/lib" "$ST/usr/x86_64-linux-musl"
cp -a "$NATIVE_OUT/include/." "$ST/usr/include/"
ln -sf ../include "$ST/usr/x86_64-linux-musl/include"
# Exclude C++ stdlib headers here (shipped cleanly inside g++)
rm -rf "$ST/usr/include/c++"
if [ -f "$WORK/linux-7.3.7/Makefile" ]; then
  HDR_TMP=$(mktemp -d)
  make -C "$WORK/linux-7.3.7" ARCH=x86 INSTALL_HDR_PATH="$HDR_TMP" headers_install >/dev/null
  cp -a "$HDR_TMP/include/." "$ST/usr/include/"
  rm -rf "$HDR_TMP"
fi
for f in "$NATIVE_OUT/lib/"*.o "$NATIVE_OUT/lib/"*.a; do
  [ -e "$f" ] || continue
  base=$(basename "$f")
  case "$base" in
    libstdc++*|libsupc++*) continue ;;
  esac
  cp -a "$f" "$ST/usr/lib/$base"
done
build_pkg "musl-dev" "1.2.5" "$ST" "musl 1.2.5 + Linux 7.3.7 UAPI headers & static C libs" "musl-libc"

# 3d. binutils
ST=$(mktemp -d)
mkdir -p "$ST/usr/bin" "$ST/usr/x86_64-linux-musl/bin"
for tool in addr2line ar as c++filt elfedit gprof ld ld.bfd nm objcopy objdump ranlib readelf size strings strip; do
  if [ -x "$NATIVE_OUT/bin/$tool" ]; then
    cp "$NATIVE_OUT/bin/$tool" "$ST/usr/bin/$tool"
    "$STRIP" --strip-unneeded "$ST/usr/bin/$tool" 2>/dev/null || true
    ln -sf "../../bin/$tool" "$ST/usr/x86_64-linux-musl/bin/$tool"
  fi
done
build_pkg "binutils" "2.44" "$ST" "GNU Binutils 2.44 assembler, linker & ELF tools" "musl-libc"

# 3e. make
ST=$(mktemp -d)
mkdir -p "$ST/usr/bin"
cp "$MAKE_BLD/stage/usr/bin/make" "$ST/usr/bin/make"
build_pkg "make" "4.4.1" "$ST" "GNU Make 4.4.1 build automation tool" "musl-libc"

# 3f. gcc (C compiler + cc1 + collect2 + libgcc target objects)
ST=$(mktemp -d)
mkdir -p "$ST/usr/bin" "$ST/usr/libexec/gcc/x86_64-linux-musl/$GCC_VER" "$ST/usr/lib/gcc/x86_64-linux-musl/$GCC_VER"
for tool in gcc cpp gcov gcov-dump gcov-tool; do
  if [ -x "$NATIVE_OUT/bin/$tool" ]; then
    cp "$NATIVE_OUT/bin/$tool" "$ST/usr/bin/$tool"
    "$STRIP" --strip-unneeded "$ST/usr/bin/$tool" 2>/dev/null || true
  fi
done
ln -sf gcc "$ST/usr/bin/cc"
ln -sf gcc "$ST/usr/bin/x86_64-linux-musl-gcc"

LIBEXEC_SRC="$NATIVE_OUT/libexec/gcc/x86_64-linux-musl/$GCC_VER"
LIBEXEC_DST="$ST/usr/libexec/gcc/x86_64-linux-musl/$GCC_VER"
mkdir -p "$LIBEXEC_DST"
for prog in cc1 collect2; do
  if [ -x "$LIBEXEC_SRC/$prog" ]; then
    cp "$LIBEXEC_SRC/$prog" "$LIBEXEC_DST/$prog"
    "$STRIP" --strip-unneeded "$LIBEXEC_DST/$prog" 2>/dev/null || true
  fi
done

LIBGCC_SRC="$NATIVE_OUT/lib/gcc/x86_64-linux-musl/$GCC_VER"
LIBGCC_DST="$ST/usr/lib/gcc/x86_64-linux-musl/$GCC_VER"
mkdir -p "$LIBGCC_DST"
cp -a "$LIBGCC_SRC/." "$LIBGCC_DST/"
rm -rf "$LIBGCC_DST/install-tools"
find "$LIBGCC_DST" -type f -name '*.o' -o -name '*.a' | xargs -r "$STRIP" --strip-debug 2>/dev/null || true
build_pkg "gcc" "$GCC_VER" "$ST" "GNU C Compiler (GCC 14.2.0) for ZyrecaOS" "binutils,musl-dev"

# 3g. g++ (C++ compiler + cc1plus + libstdc++ headers & static archives)
ST=$(mktemp -d)
mkdir -p "$ST/usr/bin" "$ST/usr/libexec/gcc/x86_64-linux-musl/$GCC_VER" "$ST/usr/include" "$ST/usr/lib"
for tool in g++ c++; do
  if [ -x "$NATIVE_OUT/bin/$tool" ]; then
    cp "$NATIVE_OUT/bin/$tool" "$ST/usr/bin/$tool"
    "$STRIP" --strip-unneeded "$ST/usr/bin/$tool" 2>/dev/null || true
  fi
done
ln -sf g++ "$ST/usr/bin/x86_64-linux-musl-g++"
cp "$NATIVE_OUT/libexec/gcc/x86_64-linux-musl/$GCC_VER/cc1plus" "$ST/usr/libexec/gcc/x86_64-linux-musl/$GCC_VER/cc1plus"
"$STRIP" --strip-unneeded "$ST/usr/libexec/gcc/x86_64-linux-musl/$GCC_VER/cc1plus" 2>/dev/null || true
cp -a "$NATIVE_OUT/include/c++" "$ST/usr/include/"
for f in "$NATIVE_OUT/lib/libstdc++"*".a" "$NATIVE_OUT/lib/libsupc++"*".a"; do
  [ -e "$f" ] && cp -a "$f" "$ST/usr/lib/"
done
"$STRIP" --strip-debug "$ST/usr/lib/libstdc++"*".a" "$ST/usr/lib/libsupc++"*".a" 2>/dev/null || true
build_pkg "g++" "$GCC_VER" "$ST" "GNU C++ Compiler (G++ 14.2.0 + STL headers)" "gcc,libstdc++"

# 3h. dev-essentials meta package
ST=$(mktemp -d)
build_pkg "dev-essentials" "0.4.2" "$ST" "Complete C/C++ build suite (gcc, g++, binutils, make, musl-dev)" "gcc,g++,make"

echo "=== 4/4 Verifying every .zpkg fits < 25 MiB Cloudflare limit ==="
for z in "$REPO_DIR/packages/"*.zpkg; do
  sz=$(stat -c%s "$z")
  printf "  %-42s %10d bytes\n" "$(basename "$z")" "$sz"
  if [ "$sz" -ge 26214400 ]; then
    echo "WARNING/ERROR: $z exceeds 25 MiB limit!"
    exit 1
  fi
done
cat "$REPO_DIR/INDEX.txt"
