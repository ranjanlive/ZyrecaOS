#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_DIR="${1:-/mnt/g/CustomOS-Research/source/network}"
OUT_BIN="${2:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"
OUT_FW="${3:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-firmware/lib/firmware}"

BLD="$WORK/net_build"
SYS="$WORK/musl_sysroot"
UAPI="$WORK/musl_uapi"

mkdir -p "$BLD" "$SYS" "$UAPI" "$OUT_BIN" "$OUT_FW"
rm -rf "$UAPI"/*
ln -s /usr/include/linux "$UAPI/linux"
ln -s /usr/include/asm-generic "$UAPI/asm-generic"
ln -s /usr/include/x86_64-linux-gnu/asm "$UAPI/asm"
ln -s /usr/include/mtd "$UAPI/mtd"

export PKG_CONFIG_LIBDIR="$SYS/lib/pkgconfig"
export PKG_CONFIG_PATH="$SYS/lib/pkgconfig"

if [ "${FORCE:-0}" = "1" ] || [ ! -f "$SYS/lib/libssl.a" ] || [ ! -x "$OUT_BIN/iw" ]; then
  echo "=== 1/7 Building static zlib-1.4 ==="
  rm -rf "$BLD/zlib-1.4"
  tar -xf "$SRC_DIR/zlib-1.4.tar.gz" -C "$BLD"
  (
    cd "$BLD/zlib-1.4"
    CC="musl-gcc" CFLAGS="-Os" ./configure --prefix="$SYS" --static
    make -j"$(nproc)"
    make install
  )

  echo "=== 2/7 Building static libnl-3.12.0 ==="
  rm -rf "$BLD/libnl-3.12.0"
  tar -xf "$SRC_DIR/libnl-3.12.0.tar.gz" -C "$BLD"
  (
    cd "$BLD/libnl-3.12.0"
    CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os" \
      ./configure --prefix="$SYS" --disable-shared --enable-static --disable-pthreads --disable-cli
    make -j"$(nproc)"
    make install
  )

  echo "=== 3/7 Building static openssl-3.6.5 ==="
  rm -rf "$BLD/openssl-3.6.5"
  tar -xf "$SRC_DIR/openssl-3.6.5.tar.gz" -C "$BLD"
  (
    cd "$BLD/openssl-3.6.5"
    CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os" \
      ./Configure linux-x86_64 no-shared no-tests no-docs no-apps no-async \
      --prefix="$SYS" --libdir=lib --openssldir=/etc/ssl
    make -j"$(nproc)"
    make install_sw
  )

  echo "=== 4/7 Building static iw-6.17 ==="
  rm -rf "$BLD/iw-6.17"
  tar -xf "$SRC_DIR/iw-6.17.tar.xz" -C "$BLD"
  (
    cd "$BLD/iw-6.17"
    sed -i 's/pkg-config /pkg-config --static /g' Makefile
    make -j"$(nproc)" CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os -I$SYS/include/libnl3" \
      LDFLAGS="-static -L$SYS/lib" LIBS="-lnl-genl-3 -lnl-3"
    strip iw
    cp iw "$OUT_BIN/iw"
  )
else
  echo "=== Reusing cached zlib, libnl, openssl, iw in $SYS ==="
fi

echo "=== 5/7 Building static wpa_supplicant-2.12 (WPA2/WPA3) ==="
rm -rf "$BLD/wpa_supplicant-2.12"
tar -xf "$SRC_DIR/wpa_supplicant-2.12.tar.gz" -C "$BLD"
(
  cd "$BLD/wpa_supplicant-2.12/wpa_supplicant"
  cp defconfig .config
  sed -i 's/^CONFIG_CTRL_IFACE_DBUS/# CONFIG_CTRL_IFACE_DBUS/g' .config
  cat << EOF >> .config
CONFIG_LIBNL32=y
CONFIG_TLS=openssl
CONFIG_SAE=y
CONFIG_OWE=y
CONFIG_IEEE80211W=y
CFLAGS += -Os -I$SYS/include -I$SYS/include/libnl3 -DCONFIG_LIBNL32
LDFLAGS += -static -L$SYS/lib
LIBS += -lnl-genl-3 -lnl-3 -lssl -lcrypto -lz
LIBS_c += -static -L$SYS/lib
EOF
  make -j"$(nproc)" CC="musl-gcc -idirafter $UAPI" wpa_supplicant wpa_cli wpa_passphrase
  strip wpa_supplicant wpa_cli wpa_passphrase
  cp wpa_supplicant wpa_cli wpa_passphrase "$OUT_BIN/"
)

echo "=== 6/7 Building static dropbear-2026.94 (SSH/SCP multi-call) ==="
rm -rf "$BLD/dropbear-2026.94"
tar -xf "$SRC_DIR/dropbear-2026.94.tar.bz2" -C "$BLD"
(
  cd "$BLD/dropbear-2026.94"
  CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os -I$SYS/include" LDFLAGS="-static -L$SYS/lib" \
    ./configure --prefix="$SYS" --enable-static --disable-pam --disable-lastlog \
    --disable-utmp --disable-utmpx --disable-wtmp --disable-wtmpx --with-zlib="$SYS"
  make -j"$(nproc)" PROGRAMS="dropbear dbclient dropbearkey dropbearconvert scp" MULTI=1 STATIC=1
  strip dropbearmulti
  cp dropbearmulti "$OUT_BIN/dropbearmulti"
)

echo "=== 7/7 Building static curl-8.23.0 (HTTPS/TLS 1.3) ==="
rm -rf "$BLD/curl-8.23.0"
tar -xf "$SRC_DIR/curl-8.23.0.tar.xz" -C "$BLD"
(
  cd "$BLD/curl-8.23.0"
  CC="musl-gcc -idirafter $UAPI" CFLAGS="-Os -I$SYS/include" LDFLAGS="-static -L$SYS/lib" \
    LIBS="-lssl -lcrypto -lz" \
    ./configure --prefix="$SYS" --disable-shared --enable-static \
    --with-openssl="$SYS" --with-zlib="$SYS" \
    --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt \
    --without-libpsl --without-brotli --without-zstd --without-libidn2 --without-nghttp2 \
    --disable-ldap --disable-ldaps --disable-docs
  make -j"$(nproc)" curl_LDFLAGS="-all-static"
  strip src/curl
  cp src/curl "$OUT_BIN/curl"
)

echo "=== Installing wireless-regdb ==="
rm -rf "$BLD/wireless-regdb-2026.09.03"
tar -xf "$SRC_DIR/wireless-regdb-2026.09.03.tar.xz" -C "$BLD"
cp "$BLD/wireless-regdb-2026.09.03/regulatory.db" "$OUT_FW/regulatory.db"
cp "$BLD/wireless-regdb-2026.09.03/regulatory.db.p7s" "$OUT_FW/regulatory.db.p7s"

(cd "$OUT_BIN" && sha256sum busybox busybox.config iw wpa_supplicant wpa_cli wpa_passphrase dropbearmulti curl > SHA256SUMS.txt)
file "$OUT_BIN/iw" "$OUT_BIN/wpa_supplicant" "$OUT_BIN/wpa_cli" "$OUT_BIN/wpa_passphrase" "$OUT_BIN/dropbearmulti" "$OUT_BIN/curl"
ls -lh "$OUT_BIN"
