#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC="${1:-/mnt/g/CustomOS-Research/source/cli2}"
SRC_NET="${SRC_NET:-/mnt/g/CustomOS-Research/source/network}"
SRC_TOOLS="${SRC_TOOLS:-/mnt/g/CustomOS-Research/source/tools}"
SRC_DISK="${SRC_DISK:-/mnt/g/CustomOS-Research/source/disk}"
XTOOLS="${XTOOLS:-$WORK/xtools}"
PYDEPS="${PYDEPS:-$WORK/py_deps}"
REPO_DIR="${2:-/mnt/g/CustomOS-Research/repo/x86_64}"

[ -x "$XTOOLS/bin/x86_64-linux-musl-gcc" ] || { echo "Run scripts/11-build-musl-cross.sh first!"; exit 1; }
[ -f "$PYDEPS/lib64/libssl.so.3" ] || { echo "Run scripts/13-build-python3-zpkg.sh first!"; exit 1; }

export PATH="$XTOOLS/bin:$PATH"
CC="x86_64-linux-musl-gcc"
CXX="x86_64-linux-musl-g++"
AR="x86_64-linux-musl-ar"
RANLIB="x86_64-linux-musl-ranlib"
STRIP="x86_64-linux-musl-strip"

BLD="$WORK/cli2_build"
DEPS="$WORK/cli2_deps"
FORCE="${FORCE:-0}"
mkdir -p "$BLD" "$DEPS" "$REPO_DIR/packages"

strip_tree() {
  local dir="$1"
  find "$dir" -type f \( -name '*.so*' -o -perm -111 \) -exec "$STRIP" --strip-unneeded {} + 2>/dev/null || true
}

refresh_config_sub() {
  local sub="/mnt/g/CustomOS-Research/source/dev/config.sub"
  [ -f "$sub" ] || sub="/usr/share/misc/config.sub"
  if [ -f "$sub" ]; then
    find "$1" -name config.sub -exec cp -f "$sub" {} \;
  fi
}

pkg_done() {
  local pat="$1"
  [ "$FORCE" != "1" ] && compgen -G "$REPO_DIR/packages/${pat}" >/dev/null
}

echo "=== 0/11 Building cross-compiled support libs (ncursesw, libusb, libmnl, libevent, libcurl) ==="
# 0a. ncursesw (static PIC + terminfo)
if [ "$FORCE" = "1" ] || [ ! -f "$DEPS/lib/libncursesw.a" ]; then
  rm -rf "$BLD/ncurses"
  mkdir -p "$BLD/ncurses"
  tar -xf "$SRC_TOOLS/ncurses-6.6.tar.gz" -C "$BLD/ncurses"
  (
    cd "$BLD/ncurses/ncurses-6.6"
    CC="$CC" CPPFLAGS="-P -fPIC" CFLAGS="-Os -fPIC" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu \
        --prefix="$DEPS" --without-shared --with-normal --enable-widec \
        --without-ada --without-cxx --without-cxx-binding --without-manpages \
        --without-tests --with-fallbacks=linux,vt100,xterm,xterm-256color,screen-256color,tmux-256color
    make -j"$(nproc)"
    make install
    ln -sf libncursesw.a "$DEPS/lib/libtinfow.a" 2>/dev/null || true
    ln -sf libncursesw.a "$DEPS/lib/libtinfo.a" 2>/dev/null || true
    ln -sf libncursesw.a "$DEPS/lib/libncurses.a" 2>/dev/null || true
    ln -sf libformw.a "$DEPS/lib/libform.a" 2>/dev/null || true
    ln -sf libmenuw.a "$DEPS/lib/libmenu.a" 2>/dev/null || true
    ln -sf libpanelw.a "$DEPS/lib/libpanel.a" 2>/dev/null || true
    for h in "$DEPS"/include/ncursesw/*.h; do
      ln -sf "ncursesw/$(basename "$h")" "$DEPS/include/$(basename "$h")"
    done
  )
fi

# 0b. libusb-1.0 (static PIC, --disable-udev)
if [ "$FORCE" = "1" ] || [ ! -f "$DEPS/lib/libusb-1.0.a" ]; then
  rm -rf "$BLD/libusb"
  mkdir -p "$BLD/libusb"
  tar -xf "$SRC/libusb-1.0.27.tar.bz2" -C "$BLD/libusb"
  (
    cd "$BLD/libusb/libusb-1.0.27"
    CC="$CC" CFLAGS="-Os -fPIC" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix="$DEPS" --enable-static --disable-shared --disable-udev
    make -j"$(nproc)"
    make install
  )
fi

# 0c. libmnl (static PIC for ethtool)
if [ "$FORCE" = "1" ] || [ ! -f "$DEPS/lib/libmnl.a" ]; then
  rm -rf "$BLD/libmnl"
  mkdir -p "$BLD/libmnl"
  tar -xf "$SRC/libmnl-1.0.5.tar.bz2" -C "$BLD/libmnl"
  (
    cd "$BLD/libmnl/libmnl-1.0.5"
    CC="$CC" CFLAGS="-Os -fPIC" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix="$DEPS" --enable-static --disable-shared
    make -j"$(nproc)"
    make install
  )
fi

# 0d. libevent (static PIC for tmux)
if [ "$FORCE" = "1" ] || [ ! -f "$DEPS/lib/libevent.a" ]; then
  rm -rf "$BLD/libevent"
  mkdir -p "$BLD/libevent"
  tar -xf "$SRC/libevent-2.1.12-stable.tar.gz" -C "$BLD/libevent"
  (
    cd "$BLD/libevent/libevent-2.1.12-stable"
    CC="$CC" CFLAGS="-Os -fPIC" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix="$DEPS" --enable-static --disable-shared --disable-openssl --disable-samples --disable-libevent-regress
    make -j"$(nproc)"
    make install
  )
fi

# 0e. libcurl (shared against OpenSSL 3.6.5 + zlib 1.4 in PYDEPS, for git HTTPS)
if [ "$FORCE" = "1" ] || [ ! -f "$DEPS/lib/libcurl.so.4" ]; then
  rm -rf "$BLD/curl"
  mkdir -p "$BLD/curl"
  tar -xf "$SRC_NET/curl-8.23.0.tar.xz" -C "$BLD/curl"
  (
    cd "$BLD/curl/curl-8.23.0"
    PKG_CONFIG_LIBDIR="$PYDEPS/lib/pkgconfig:$PYDEPS/lib64/pkgconfig" \
    CC="$CC" CFLAGS="-Os" CPPFLAGS="-I$PYDEPS/include" \
    LDFLAGS="-L$PYDEPS/lib -L$PYDEPS/lib64 -Wl,-rpath,/usr/lib" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix="$DEPS" \
        --with-openssl="$PYDEPS" --with-zlib="$PYDEPS" \
        --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt \
        --without-libpsl --without-nghttp2 --without-zstd --without-brotli \
        --disable-ldap --disable-ares --enable-shared --disable-static
    make -j"$(nproc)"
    make install
  )
fi

echo "=== 1/11 pciutils (lspci + pci.ids.gz) ==="
if ! pkg_done "pciutils-*.zpkg"; then
  rm -rf "$BLD/pciutils"
  mkdir -p "$BLD/pciutils"
  tar -xf "$SRC/pciutils-3.13.0.tar.gz" -C "$BLD/pciutils"
  ST=$(mktemp -d)
  (
    cd "$BLD/pciutils/pciutils-3.13.0"
    make -j"$(nproc)" CC="$CC" AR="$AR" RANLIB="$RANLIB" \
      HOST=x86_64-linux-gnu CROSS_COMPILE=x86_64-linux-musl- \
      PREFIX=/usr SBINDIR=/usr/sbin SHAREDIR=/usr/share IDSDIR=/usr/share \
      ZLIB=no DNS=no SHARED=no LIBKMOD=no HWDB=no \
      OPT="-Os" LDFLAGS=""
    make PREFIX=/usr SBINDIR=/usr/sbin SHAREDIR=/usr/share IDSDIR=/usr/share \
      ZLIB=no DNS=no SHARED=no LIBKMOD=no HWDB=no DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/share/man" "$ST/usr/share/pci.ids.gz" 2>/dev/null || true
  gzip -dc "$SRC/pci.ids.gz" > "$ST/usr/share/pci.ids"
  [ -x "$ST/usr/bin/lspci" ] && [ ! -e "$ST/usr/sbin/lspci" ] && ln -sf /usr/bin/lspci "$ST/usr/sbin/lspci"
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/pciutils-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    pciutils "3.13.0" "$ST" "PCI bus inspection tools (lspci, setpci + pci.ids)" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 2/11 usbutils (lsusb + usb-devices + usb.ids) ==="
if ! pkg_done "usbutils-*.zpkg"; then
  rm -rf "$BLD/usbutils"
  mkdir -p "$BLD/usbutils"
  tar -xf "$SRC/usbutils-007.tar.xz" -C "$BLD/usbutils"
  refresh_config_sub "$BLD/usbutils"
  ST=$(mktemp -d)
  (
    cd "$BLD/usbutils/usbutils-007"
    PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig" \
    CC="$CC" CFLAGS="-Os -I$DEPS/include/libusb-1.0" \
    LIBUSB_CFLAGS="-I$DEPS/include/libusb-1.0" \
    LIBUSB_LIBS="-L$DEPS/lib -lusb-1.0 -lpthread" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --datadir=/usr/share --disable-zlib
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  gzip -dc "$SRC/usb.ids.gz" > "$ST/usr/share/usb.ids"
  rm -rf "$ST/usr/share/man" "$ST/usr/share/pkgconfig" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/usbutils-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    usbutils "007" "$ST" "USB device inspection tools (lsusb, usb-devices + usb.ids)" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 3/11 alsa-utils (alsa-lib + aplay, arecord, amixer, alsamixer, alsactl) ==="
if ! pkg_done "alsa-utils-*.zpkg"; then
  rm -rf "$BLD/alsa"
  mkdir -p "$BLD/alsa"
  tar -xf "$SRC/alsa-lib-1.2.13.tar.bz2" -C "$BLD/alsa"
  tar -xf "$SRC/alsa-utils-1.2.13.tar.bz2" -C "$BLD/alsa"
  refresh_config_sub "$BLD/alsa"
  ALSA_SYS="$WORK/alsa_sys"
  rm -rf "$ALSA_SYS"
  (
    cd "$BLD/alsa/alsa-lib-1.2.13"
    CC="$CC" CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --enable-shared --disable-static --disable-python --with-configdir=/usr/share/alsa
    make -j"$(nproc)"
    make DESTDIR="$ALSA_SYS" install
  )
  rm -f "$ALSA_SYS/usr/lib/"*.la
  ST=$(mktemp -d)
  cp -a "$ALSA_SYS/." "$ST/"
  (
    cd "$BLD/alsa/alsa-utils-1.2.13"
    PKG_CONFIG_LIBDIR="$ALSA_SYS/usr/lib/pkgconfig:$DEPS/lib/pkgconfig" \
    CC="$CC" \
    CFLAGS="-Os -I$ALSA_SYS/usr/include -I$DEPS/include -I$DEPS/include/ncursesw" \
    LDFLAGS="-L$ALSA_SYS/usr/lib -L$DEPS/lib -Wl,-rpath,/usr/lib" \
    LIBS="-L$DEPS/lib -lformw -lmenuw -lpanelw -lncursesw" \
    CURSES_CFLAGS="-I$DEPS/include -I$DEPS/include/ncursesw" \
    CURSES_LIBS="-L$DEPS/lib -lformw -lmenuw -lpanelw -lncursesw" \
    NCURSESW_CFLAGS="-I$DEPS/include -I$DEPS/include/ncursesw" \
    NCURSESW_LIBS="-L$DEPS/lib -lncursesw" \
    ncursesw5_config=no \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr \
        --with-alsa-prefix="$ALSA_SYS/usr/lib" \
        --with-alsa-inc-prefix="$ALSA_SYS/usr/include" \
        --with-curses=ncursesw \
        --disable-alsaconf --disable-xmlto --disable-rst2man --disable-nls --disable-bat \
        --disable-alsabat --with-udev-rules-dir=/usr/lib/udev/rules.d
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/man" "$ST/usr/share/aclocal" "$ST/usr/lib/"*.la 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/alsa-utils-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    alsa-utils "1.2.13" "$ST" "ALSA sound library & utilities (aplay, arecord, amixer, alsamixer, alsactl)" "musl-libc" "$REPO_DIR"
  rm -rf "$ST" "$ALSA_SYS"
fi

echo "=== 4/11 ethtool (NIC link, speed, offload & driver diagnostics) ==="
if ! pkg_done "ethtool-*.zpkg"; then
  rm -rf "$BLD/ethtool"
  mkdir -p "$BLD/ethtool"
  tar -xf "$SRC/ethtool-6.11.tar.xz" -C "$BLD/ethtool"
  ST=$(mktemp -d)
  (
    cd "$BLD/ethtool/ethtool-6.11"
    PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig" \
    CC="$CC" CFLAGS="-Os -I$DEPS/include" LDFLAGS="-L$DEPS/lib" \
    MNL_CFLAGS="-I$DEPS/include" MNL_LIBS="-L$DEPS/lib -lmnl" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/share/man" "$ST/usr/share/bash-completion" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/ethtool-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    ethtool "6.11" "$ST" "Ethernet link, PHY, speed & driver diagnostics tool" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 5/11 rfkill (standalone wireless/Bluetooth RF kill switch utility) ==="
if ! pkg_done "rfkill-*.zpkg"; then
  rm -rf "$BLD/rfkill"
  mkdir -p "$BLD/rfkill"
  tar -xf "$SRC_DISK/util-linux-2.42.4.tar.xz" -C "$BLD/rfkill"
  ST=$(mktemp -d)
  (
    cd "$BLD/rfkill/util-linux-2.42.4"
    CC="$CC" CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr \
        --enable-static --disable-shared \
        --disable-all-programs --enable-libsmartcols --enable-rfkill --disable-nls --without-python --without-systemd --without-udev
    make -j"$(nproc)" rfkill
    mkdir -p "$ST/usr/sbin"
    if [ -f .libs/rfkill ]; then
      cp .libs/rfkill "$ST/usr/sbin/rfkill"
    else
      cp rfkill "$ST/usr/sbin/rfkill"
    fi
    chmod +x "$ST/usr/sbin/rfkill"
  )
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/rfkill-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    rfkill "2.42.4" "$ST" "Linux RF switch tool for Wi-Fi and Bluetooth radios" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 6/11 bash (GNU Bourne-Again SHell 5.2.37) ==="
if ! pkg_done "bash-*.zpkg"; then
  rm -rf "$BLD/bash"
  mkdir -p "$BLD/bash"
  tar -xf "$SRC/bash-5.2.37.tar.gz" -C "$BLD/bash"
  refresh_config_sub "$BLD/bash"
  ST=$(mktemp -d)
  (
    cd "$BLD/bash/bash-5.2.37"
    CC="$CC" CFLAGS="-Os -I$DEPS/include -Wno-implicit-function-declaration -Wno-int-conversion" \
    LDFLAGS="-L$DEPS/lib" \
    bash_cv_getcwd_malloc=yes \
    ac_cv_func_mmap_fixed_mapped=yes \
    bash_cv_getenv_redef=no \
    bash_cv_pgrp_pipe=yes \
    bash_cv_job_control_missing=present \
    bash_cv_sys_named_pipes=present \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --without-bash-malloc --disable-nls
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/man" "$ST/usr/share/info" "$ST/usr/share/doc" "$ST/usr/lib/bash" 2>/dev/null || true
  mkdir -p "$ST/bin"
  ln -sf /usr/bin/bash "$ST/bin/bash"
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/bash-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    bash "5.2.37" "$ST" "GNU Bourne-Again SHell (interactive & scripting)" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 7/11 tree (directory tree visualizer 2.2.1) ==="
if ! pkg_done "tree-*.zpkg"; then
  rm -rf "$BLD/tree"
  mkdir -p "$BLD/tree"
  tar -xf "$SRC/tree-2.2.1.tar.gz" -C "$BLD/tree"
  ST=$(mktemp -d)
  (
    cd "$BLD/tree/unix-tree-2.2.1"
    make -j"$(nproc)" CC="$CC" CFLAGS="-Os -Wall -DLINUX -D_LARGEFILE64_SOURCE -D_FILE_OFFSET_BITS=64" LDFLAGS=""
    mkdir -p "$ST/usr/bin"
    cp tree "$ST/usr/bin/tree"
    chmod +x "$ST/usr/bin/tree"
  )
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/tree-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    tree "2.2.1" "$ST" "Recursive colored directory listing tool" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 8/11 unzip (Info-ZIP UnZip 6.0) ==="
if ! pkg_done "unzip-*.zpkg"; then
  rm -rf "$BLD/unzip"
  mkdir -p "$BLD/unzip"
  tar -xf "$SRC/unzip60.tar.gz" -C "$BLD/unzip"
  ST=$(mktemp -d)
  (
    cd "$BLD/unzip/unzip60"
    make -j"$(nproc)" -f unix/Makefile unzips \
      CC="$CC" LD="$CC" \
      CF="-Os -I. -DUNIX -DLARGE_FILE_SUPPORT -DUNICODE_SUPPORT -DUNICODE_WCHAR -DUTF8_MAYBE_NATIVE -DHAVE_DIRENT_H -DHAVE_TERMIOS_H -DNO_LCHMOD -Wno-implicit-function-declaration -Wno-implicit-int -Wno-incompatible-pointer-types -Wno-int-conversion" \
      LF2=""
    mkdir -p "$ST/usr/bin"
    cp unzip funzip unzipsfx "$ST/usr/bin/"
    chmod +x "$ST/usr/bin/"*
  )
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/unzip-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    unzip "6.0" "$ST" "Info-ZIP UnZip 6.0 archive extractor" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 9/11 rsync (fast incremental file sync 3.4.1) ==="
if ! pkg_done "rsync-*.zpkg"; then
  rm -rf "$BLD/rsync"
  mkdir -p "$BLD/rsync"
  tar -xf "$SRC/rsync-3.4.1.tar.gz" -C "$BLD/rsync"
  ST=$(mktemp -d)
  (
    cd "$BLD/rsync/rsync-3.4.1"
    CC="$CC" CXX="$CXX" CFLAGS="-Os -I$PYDEPS/include" CXXFLAGS="-Os -I$PYDEPS/include" CPPFLAGS="-I$PYDEPS/include" LDFLAGS="-L$PYDEPS/lib -L$PYDEPS/lib64 -Wl,-rpath,/usr/lib" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr \
        --disable-roll-simd --disable-xxhash --disable-zstd --disable-lz4 --disable-md2man --disable-acl-support --disable-xattr-support
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/share/man" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/rsync-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    rsync "3.4.1" "$ST" "Fast incremental remote & local file synchronization tool" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 10/11 tmux (terminal multiplexer 3.5a + terminfo) ==="
if ! pkg_done "tmux-*.zpkg"; then
  rm -rf "$BLD/tmux"
  mkdir -p "$BLD/tmux"
  tar -xf "$SRC/tmux-3.5a.tar.gz" -C "$BLD/tmux"
  refresh_config_sub "$BLD/tmux"
  ST=$(mktemp -d)
  (
    cd "$BLD/tmux/tmux-3.5a"
    PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig" \
    CC="$CC" \
    CFLAGS="-Os -I$DEPS/include -I$DEPS/include/ncursesw" \
    LDFLAGS="-L$DEPS/lib" \
    LIBEVENT_CFLAGS="-I$DEPS/include" \
    LIBEVENT_LIBS="-L$DEPS/lib -levent" \
    LIBNCURSESW_CFLAGS="-I$DEPS/include -I$DEPS/include/ncursesw" \
    LIBNCURSESW_LIBS="-L$DEPS/lib -lncursesw" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --disable-utf8proc
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/share/man" 2>/dev/null || true
  for ti in s/screen-256color t/tmux-256color s/screen x/xterm-256color; do
    if [ -f "$DEPS/share/terminfo/$ti" ]; then
      mkdir -p "$ST/usr/share/terminfo/$(dirname "$ti")"
      cp "$DEPS/share/terminfo/$ti" "$ST/usr/share/terminfo/$ti"
    fi
  done
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/tmux-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    tmux "3.5a" "$ST" "Terminal multiplexer with 256-color terminfo" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 11/11 vim 9.1 & git 2.49.0 (OpenSSL 3.6.5 HTTPS) ==="
if ! pkg_done "vim-*.zpkg"; then
  rm -rf "$BLD/vim"
  mkdir -p "$BLD/vim"
  tar -xf "$SRC/vim-9.1.1198.tar.gz" -C "$BLD/vim"
  refresh_config_sub "$BLD/vim"
  ST=$(mktemp -d)
  (
    cd "$BLD/vim/vim-9.1.1198"
    CC="$CC" \
    CFLAGS="-Os -I$DEPS/include -I$DEPS/include/ncursesw" \
    CPPFLAGS="-I$DEPS/include -I$DEPS/include/ncursesw" \
    LDFLAGS="-L$DEPS/lib" \
    LIBS="-lncursesw" \
    vim_cv_toupper_broken=no \
    vim_cv_terminfo=yes \
    vim_cv_tgetent=zero \
    vim_cv_tty_group=tty \
    vim_cv_tty_mode=0620 \
    vim_cv_getcwd_broken=no \
    vim_cv_stat_ignores_slash=no \
    vim_cv_memmove_handles_overlap=yes \
    vim_cv_bcopy_handles_overlap=yes \
    vim_cv_memcpy_handles_overlap=yes \
    ac_cv_sizeof_int=4 \
    ac_cv_small_wchar_t=no \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr \
        --with-tlib=ncursesw --enable-multibyte --with-features=normal \
        --disable-gui --without-x --disable-nls --disable-gpm --disable-selinux --disable-canberra --with-modified-by="ZyrecaOS"
    make -j"$(nproc)"
    make DESTDIR="$ST" install
  )
  rm -rf "$ST/usr/share/man" "$ST/usr/share/vim/vim91/doc" "$ST/usr/share/vim/vim91/tutor" "$ST/usr/share/vim/vim91/spell" "$ST/usr/share/icons" "$ST/usr/share/applications" 2>/dev/null || true
  rm -f "$ST/usr/bin/vi" "$ST/usr/bin/view" "$ST/usr/bin/ex" "$ST/usr/bin/rview" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/vim-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    vim "9.1.1198" "$ST" "Vim 9.1 modal programmer text editor (UTF-8)" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

if ! pkg_done "git-*.zpkg"; then
  rm -rf "$BLD/git"
  mkdir -p "$BLD/git"
  tar -xf "$SRC/git-2.49.0.tar.xz" -C "$BLD/git"
  ST=$(mktemp -d)
  (
    cd "$BLD/git/git-2.49.0"
    MAKE_VARS=(
      prefix=/usr
      gitexecdir=/usr/libexec/git-core
      CC="$CC"
      AR="$AR"
      uname_S=Linux
      uname_M=x86_64
      uname_R=7.3.7-universal
      uname_V="#1 SMP"
      uname_O=GNU/Linux
      NO_TCLTK=YesPlease
      NO_GETTEXT=YesPlease
      NO_PERL=YesPlease
      NO_PYTHON=YesPlease
      NO_REGEX=NeedsStartEnd
      NO_INSTALL_HARDLINKS=
      CURLDIR="$DEPS"
      OPENSSLDIR="$PYDEPS"
      EXPATDIR="$PYDEPS"
      ZLIB_PATH="$PYDEPS"
      CURL_CONFIG=
      CURL_LIBCURL="-L$DEPS/lib -lcurl -L$PYDEPS/lib64 -lssl -lcrypto -L$PYDEPS/lib -lz"
      CFLAGS="-Os -I$PYDEPS/include -I$DEPS/include"
      LDFLAGS="-L$PYDEPS/lib -L$PYDEPS/lib64 -L$DEPS/lib -Wl,-rpath,/usr/lib -Wl,-rpath-link,$PYDEPS/lib:$PYDEPS/lib64:$DEPS/lib"
    )
    make -j"$(nproc)" "${MAKE_VARS[@]}" all
    make "${MAKE_VARS[@]}" DESTDIR="$ST" install
  )
  mkdir -p "$ST/usr/lib"
  cp -a "$DEPS/lib/"libcurl.so* "$ST/usr/lib/"
  cp -a "$PYDEPS/lib/"libexpat.so* "$ST/usr/lib/"
  rm -rf "$ST/usr/share/man" "$ST/usr/share/doc" "$ST/usr/share/perl5" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/git-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    git "2.49.0" "$ST" "Git 2.49.0 distributed VCS with OpenSSL 3.6.5 HTTPS" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== CLI Step 2 repository build complete ==="
cat "$REPO_DIR/INDEX.txt"
ls -lh "$REPO_DIR/packages"
