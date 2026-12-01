#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_PY="${1:-/mnt/g/CustomOS-Research/source/python}"
SRC_NET="${2:-/mnt/g/CustomOS-Research/source/network}"
XTOOLS="${3:-$WORK/xtools}"
REPO_DIR="${4:-/mnt/g/CustomOS-Research/repo/x86_64}"

[ -x "$XTOOLS/bin/x86_64-linux-musl-gcc" ] || { echo "Run scripts/11-build-musl-cross.sh first!"; exit 1; }
export PATH="$XTOOLS/bin:$PATH"

PY_VER="3.13.2"
LIBFFI_VER="3.4.6"
SQLITE_VER="3490100"
BZIP2_VER="1.0.8"
XZ_VER="5.6.4"
EXPAT_VER="2.6.4"

PY_TAR="Python-${PY_VER}.tar.xz"
FFI_TAR="libffi-${LIBFFI_VER}.tar.gz"
SQL_TAR="sqlite-autoconf-${SQLITE_VER}.tar.gz"
BZ2_TAR="bzip2-${BZIP2_VER}.tar.gz"
XZ_TAR="xz-${XZ_VER}.tar.xz"
EXP_TAR="expat-${EXPAT_VER}.tar.xz"

mkdir -p "$SRC_PY" "$REPO_DIR/packages"

dl_py() {
  local fname="$1" url="$2"
  if [ ! -f "$SRC_PY/$fname" ]; then
    echo "Downloading $fname ..."
    curl -fL --connect-timeout 15 -o "$SRC_PY/${fname}.part" "$url"
    mv "$SRC_PY/${fname}.part" "$SRC_PY/$fname"
  fi
}

echo "=== 1/5 Fetching Python & runtime library sources into $SRC_PY ==="
dl_py "$PY_TAR"  "https://www.python.org/ftp/python/${PY_VER}/${PY_TAR}"
dl_py "$FFI_TAR" "https://github.com/libffi/libffi/releases/download/v${LIBFFI_VER}/${FFI_TAR}"
dl_py "$SQL_TAR" "https://www.sqlite.org/2025/${SQL_TAR}"
dl_py "$BZ2_TAR" "https://sourceware.org/pub/bzip2/${BZ2_TAR}"
dl_py "$XZ_TAR"  "https://github.com/tukaani-project/xz/releases/download/v${XZ_VER}/${XZ_TAR}"
dl_py "$EXP_TAR" "https://github.com/libexpat/libexpat/releases/download/R_2_6_4/${EXP_TAR}"
(cd "$SRC_PY" && sha256sum "$PY_TAR" "$FFI_TAR" "$SQL_TAR" "$BZ2_TAR" "$XZ_TAR" "$EXP_TAR" > SHA256SUMS.txt)

BLD="$WORK/py_build"
PYHOST="$WORK/py_host"
PYDEPS="$WORK/py_deps"
STRIP="$XTOOLS/bin/x86_64-linux-musl-strip"

echo "=== 2/5 Building matching host Python $PY_VER (for cross-compilation) ==="
if [ "${FORCE:-0}" = "1" ] || [ ! -x "$PYHOST/bin/python3" ]; then
  rm -rf "$BLD/host_py" "$PYHOST"
  mkdir -p "$BLD/host_py"
  tar -xf "$SRC_PY/$PY_TAR" -C "$BLD/host_py"
  (
    cd "$BLD/host_py/Python-$PY_VER"
    ./configure --prefix="$PYHOST" --disable-test-modules
    make -j"$(nproc)"
    make install
  )
fi

echo "=== 3/5 Cross-compiling Python shared deps (zlib, openssl 3.6.5, ffi, sqlite, bz2, xz, expat) ==="
if [ "${FORCE:-0}" = "1" ] || [ ! -f "$PYDEPS/lib/libssl.so.3" ]; then
  rm -rf "$BLD/deps" "$PYDEPS"
  mkdir -p "$BLD/deps" "$PYDEPS"

  # zlib
  tar -xf "$SRC_NET/zlib-1.4.tar.gz" -C "$BLD/deps"
  (
    cd "$BLD/deps/zlib-1.4"
    CHOST=x86_64-linux-musl CC=x86_64-linux-musl-gcc CFLAGS="-Os -fPIC" \
      ./configure --prefix="$PYDEPS" --shared
    make -j"$(nproc)"
    make install
  )

  # openssl 3.6.5 (shared for Python _ssl & _hashlib)
  tar -xf "$SRC_NET/openssl-3.6.5.tar.gz" -C "$BLD/deps"
  (
    cd "$BLD/deps/openssl-3.6.5"
    CC=x86_64-linux-musl-gcc ./Configure linux-x86_64 \
      --prefix="$PYDEPS" --openssldir=/etc/ssl shared no-tests -Os
    make -j"$(nproc)"
    make install_sw
  )

  # libffi
  tar -xf "$SRC_PY/$FFI_TAR" -C "$BLD/deps"
  (
    cd "$BLD/deps/libffi-$LIBFFI_VER"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --prefix="$PYDEPS" --enable-shared --disable-static --disable-docs
    make -j"$(nproc)"
    make install
  )

  # sqlite3
  tar -xf "$SRC_PY/$SQL_TAR" -C "$BLD/deps"
  (
    cd "$BLD/deps/sqlite-autoconf-$SQLITE_VER"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --prefix="$PYDEPS" --enable-shared --disable-static --disable-readline
    make -j"$(nproc)"
    make install
  )

  # expat
  tar -xf "$SRC_PY/$EXP_TAR" -C "$BLD/deps"
  (
    cd "$BLD/deps/expat-$EXPAT_VER"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --prefix="$PYDEPS" --enable-shared --disable-static --without-docbook
    make -j"$(nproc)"
    make install
  )

  # xz / liblzma
  tar -xf "$SRC_PY/$XZ_TAR" -C "$BLD/deps"
  (
    cd "$BLD/deps/xz-$XZ_VER"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --prefix="$PYDEPS" --enable-shared --disable-static \
        --disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo --disable-scripts --disable-doc
    make -j"$(nproc)"
    make install
  )

  # bzip2 (PIC static + shared)
  tar -xf "$SRC_PY/$BZ2_TAR" -C "$BLD/deps"
  (
    cd "$BLD/deps/bzip2-$BZIP2_VER"
    make CC=x86_64-linux-musl-gcc AR=x86_64-linux-musl-ar RANLIB=x86_64-linux-musl-ranlib \
      CFLAGS="-Os -fPIC -D_FILE_OFFSET_BITS=64" libbz2.a
    cp libbz2.a "$PYDEPS/lib/"
    cp bzlib.h "$PYDEPS/include/"
  )
fi

echo "=== 4/5 Cross-compiling Python $PY_VER for x86_64-linux-musl ==="
STAGE="$BLD/stage"
rm -rf "$BLD/target_py" "$STAGE"
mkdir -p "$BLD/target_py" "$STAGE"
tar -xf "$SRC_PY/$PY_TAR" -C "$BLD/target_py"

cat > "$BLD/target_py/config.site" << 'EOF'
ac_cv_file__dev_ptmx=yes
ac_cv_file__dev_ptc=no
ac_cv_have_long_long_format=yes
ac_cv_buggy_getaddrinfo=no
EOF

(
  cd "$BLD/target_py/Python-$PY_VER"
  # Ensure pkg-config finds only PYDEPS (never Ubuntu host /usr/lib!)
  export CONFIG_SITE="$BLD/target_py/config.site"
  export PKG_CONFIG_PATH="$PYDEPS/lib/pkgconfig:$PYDEPS/lib64/pkgconfig"
  export PKG_CONFIG_LIBDIR="$PYDEPS/lib/pkgconfig:$PYDEPS/lib64/pkgconfig"
  export CC="x86_64-linux-musl-gcc"
  export CXX="x86_64-linux-musl-g++"
  export AR="x86_64-linux-musl-ar"
  export RANLIB="x86_64-linux-musl-ranlib"
  export READELF="x86_64-linux-musl-readelf"
  export CFLAGS="-Os -I$PYDEPS/include"
  export CPPFLAGS="-I$PYDEPS/include"
  export LDFLAGS="-L$PYDEPS/lib -L$PYDEPS/lib64 -Wl,-rpath,/usr/lib"

  ./configure \
    --host=x86_64-linux-musl \
    --build=x86_64-pc-linux-gnu \
    --with-build-python="$PYHOST/bin/python3" \
    --prefix=/usr \
    --enable-shared \
    --with-openssl="$PYDEPS" \
    --with-system-expat \
    --with-system-ffi \
    --disable-test-modules \
    --with-ensurepip=install

  make -j"$(nproc)"
  make DESTDIR="$STAGE" install
)

echo "=== 5/5 Packaging python3-3.13.2-x86_64.zpkg (< 25 MiB) ==="
mkdir -p "$STAGE/usr/lib" "$STAGE/etc/ssl"
for libdir in "$PYDEPS/lib" "$PYDEPS/lib64"; do
  [ -d "$libdir" ] || continue
  cp -a "$libdir/"libz.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"libssl.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"libcrypto.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"libffi.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"libsqlite3.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"libexpat.so* "$STAGE/usr/lib/" 2>/dev/null || true
  cp -a "$libdir/"liblzma.so* "$STAGE/usr/lib/" 2>/dev/null || true
done

# Ensure OpenSSL inside Python finds ZyrecaOS root CA bundle at /etc/ssl/cert.pem
ln -sf /etc/ssl/certs/ca-certificates.crt "$STAGE/etc/ssl/cert.pem"
ln -sf python3 "$STAGE/usr/bin/python"

# Install bundled pip cleanly into target site-packages + /usr/bin/pip3
mkdir -p "$STAGE/usr/lib/python3.13/site-packages"
PIP_WHL=$(ls "$STAGE"/usr/lib/python3.13/ensurepip/_bundled/pip-*.whl | head -n 1)
if [ -f "$PIP_WHL" ]; then
  "$PYHOST/bin/python3" -m zipfile -e "$PIP_WHL" "$STAGE/usr/lib/python3.13/site-packages/"
  cat > "$STAGE/usr/bin/pip3" << 'EOF'
#!/usr/bin/python3
import sys
from pip._internal.cli.main import main
if __name__ == '__main__':
    sys.exit(main())
EOF
  chmod +x "$STAGE/usr/bin/pip3"
  ln -sf pip3 "$STAGE/usr/bin/pip"
fi

# Trim bulky GUI/test modules to keep .zpkg fast & under Cloudflare 25 MiB limit
rm -rf "$STAGE/usr/lib/python3.13/test" \
       "$STAGE/usr/lib/python3.13/idlelib" \
       "$STAGE/usr/lib/python3.13/tkinter" \
       "$STAGE/usr/lib/python3.13/turtledemo" \
       "$STAGE/usr/lib/python3.13/turtle.py" \
       "$STAGE/usr/share/man" \
       "$STAGE/usr/bin/idle"* 2>/dev/null || true
find "$STAGE/usr/lib/python3.13" -type d -name "__pycache__" -prune -exec rm -rf {} +

# Strip all ELF binaries & shared libs
find "$STAGE/usr" -type f \( -name '*.so*' -o -executable \) -exec "$STRIP" --strip-unneeded {} + 2>/dev/null || true

rm -f "$REPO_DIR/packages/python3-"*.zpkg
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  python3 "$PY_VER" "$STAGE" "Python 3.13 runtime, SSL/TLS, sqlite3, pip & venv" "musl-libc" "$REPO_DIR"

sz=$(stat -c%s "$REPO_DIR/packages/python3-${PY_VER}-x86_64.zpkg")
echo "python3 package size: $sz bytes"
[ "$sz" -lt 26214400 ] || { echo "ERROR: python3 package exceeds 25 MiB!"; exit 1; }
rm -rf "$STAGE"
