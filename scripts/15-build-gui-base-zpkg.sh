#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC="${1:-/mnt/g/CustomOS-Research/source/gui}"
SRC_PY="${SRC_PY:-/mnt/g/CustomOS-Research/source/python}"
SRC_NET="${SRC_NET:-/mnt/g/CustomOS-Research/source/network}"
SRC_CLI2="${SRC_CLI2:-/mnt/g/CustomOS-Research/source/cli2}"
XTOOLS="${XTOOLS:-$WORK/xtools}"
PYDEPS="${PYDEPS:-$WORK/py_deps}"
REPO_DIR="${2:-/mnt/g/CustomOS-Research/repo/x86_64}"

[ -x "$XTOOLS/bin/x86_64-linux-musl-gcc" ] || { echo "Run scripts/11-build-musl-cross.sh first!"; exit 1; }
[ -x "$WORK/gui_host/bin/meson" ] || { echo "Host meson/ninja missing in $WORK/gui_host!"; exit 1; }

GUIHOST="$WORK/gui_host"
GUISYS="$WORK/gui_sys"
GUIBLD="$WORK/gui_build"
FORCE="${FORCE:-0}"
STRIP="$XTOOLS/bin/x86_64-linux-musl-strip"

export PATH="$XTOOLS/bin:$GUIHOST/bin:$PATH"
export PKG_CONFIG_PATH="$GUIHOST/share/pkgconfig:$GUIHOST/lib/pkgconfig:$GUIHOST/lib/x86_64-linux-gnu/pkgconfig"
mkdir -p "$GUISYS/usr/include" "$GUISYS/usr/lib/pkgconfig" "$GUISYS/usr/share/pkgconfig" "$GUIBLD" "$REPO_DIR/packages"

strip_tree() {
  find "$1" -type f \( -name '*.so*' -o -perm -111 \) -exec "$STRIP" --strip-unneeded {} + 2>/dev/null || true
}

pkg_done() {
  [ "$FORCE" != "1" ] && compgen -G "$REPO_DIR/packages/${1}" >/dev/null
}

stage_install_from_meson() {
  local blddir="$1" stdir="$2"
  rm -rf "$stdir"
  mkdir -p "$stdir"
  DESTDIR="$GUISYS" ninja -C "$blddir" install
  DESTDIR="$stdir" ninja -C "$blddir" install
}

echo "=== 0/6 Building host tools (gperf, wayland-scanner) & cross-sysroot seed ==="
if [ ! -x "$GUIHOST/bin/gperf" ]; then
  rm -rf "$GUIBLD/host_gperf"
  mkdir -p "$GUIBLD/host_gperf"
  tar -xf "$SRC/gperf-3.1.tar.gz" -C "$GUIBLD/host_gperf"
  (
    cd "$GUIBLD/host_gperf/gperf-3.1"
    ./configure --prefix="$GUIHOST"
    make -j"$(nproc)"
    make install
  )
fi

# Host expat/libffi not required when compiling wayland with -Dlibraries=false -Dscanner=true -Ddtd_validation=false
if [ ! -x "$GUIHOST/bin/wayland-scanner" ]; then
  rm -rf "$GUIBLD/host_wayland"
  mkdir -p "$GUIBLD/host_wayland"
  tar -xf "$SRC/wayland-1.23.0.tar.xz" -C "$GUIBLD/host_wayland"
  (
    cd "$GUIBLD/host_wayland/wayland-1.23.0"
    env -u CC -u CXX -u AR -u LD -u CFLAGS -u LDFLAGS \
      meson setup build --prefix="$GUIHOST" \
        -Dlibraries=false -Dscanner=true -Ddocumentation=false -Dtests=false -Ddtd_validation=false
    ninja -C build
    ninja -C build install
  )
fi

# Seed GUISYS with zlib, expat, libffi, and alsa-lib cleanly
if [ ! -f "$GUISYS/usr/lib/libz.so.1" ]; then
  cp -a "$PYDEPS/include/"* "$GUISYS/usr/include/" 2>/dev/null || true
  cp -a "$PYDEPS/lib/"libz.so* "$GUISYS/usr/lib/" 2>/dev/null || true
  cp -a "$PYDEPS/lib/"libexpat.so* "$GUISYS/usr/lib/" 2>/dev/null || true
  cp -a "$PYDEPS/lib/"libffi.so* "$GUISYS/usr/lib/" 2>/dev/null || true
  for pc in "$PYDEPS/lib/pkgconfig"/*.pc; do
    [ -f "$pc" ] || continue
    sed "s|^prefix=.*|prefix=/usr|g; s|$PYDEPS|/usr|g" "$pc" > "$GUISYS/usr/lib/pkgconfig/$(basename "$pc")"
  done
  # Ensure libffi.pc exists with /usr paths
  if [ -f "$GUISYS/usr/lib/pkgconfig/libffi.pc" ]; then
    sed -i 's|^libdir=.*|libdir=${exec_prefix}/lib|; s|^includedir=.*|includedir=${prefix}/include|' "$GUISYS/usr/lib/pkgconfig/libffi.pc"
  fi
fi

if [ ! -f "$GUISYS/usr/lib/libasound.so.2" ]; then
  rm -rf "$GUIBLD/alsa_lib"
  mkdir -p "$GUIBLD/alsa_lib"
  tar -xf "$SRC_CLI2/alsa-lib-1.2.13.tar.bz2" -C "$GUIBLD/alsa_lib"
  (
    cd "$GUIBLD/alsa_lib/alsa-lib-1.2.13"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu \
        --prefix=/usr --enable-shared --disable-static --disable-python --with-configdir=/usr/share/alsa
    make -j"$(nproc)"
    make DESTDIR="$GUISYS" install
  )
  rm -f "$GUISYS/usr/lib/"*.la
fi

# Create isolated pkg-config wrapper & Meson cross-file
cat > "$GUIHOST/bin/x86_64-linux-musl-pkg-config" << EOF
#!/bin/sh
export PKG_CONFIG_DIR=
export PKG_CONFIG_LIBDIR="$GUISYS/usr/lib/pkgconfig:$GUISYS/usr/share/pkgconfig"
export PKG_CONFIG_SYSROOT_DIR="$GUISYS"
exec /usr/bin/pkg-config "\$@"
EOF
chmod +x "$GUIHOST/bin/x86_64-linux-musl-pkg-config"

cat > "$GUIHOST/bin/host-pkg-config" << EOF
#!/bin/sh
export PKG_CONFIG_PATH="$GUIHOST/lib/x86_64-linux-gnu/pkgconfig:$GUIHOST/lib/pkgconfig:$GUIHOST/share/pkgconfig\${PKG_CONFIG_PATH:+:\$PKG_CONFIG_PATH}"
exec /usr/bin/pkg-config "\$@"
EOF
chmod +x "$GUIHOST/bin/host-pkg-config"

NATIVE_INI="$WORK/gui_meson_native.ini"
cat > "$NATIVE_INI" << EOF
[binaries]
pkg-config = '$GUIHOST/bin/host-pkg-config'
wayland-scanner = '$GUIHOST/bin/wayland-scanner'
EOF

CROSS_INI="$WORK/gui_meson_cross.ini"
cat > "$CROSS_INI" << EOF
[binaries]
c = '$XTOOLS/bin/x86_64-linux-musl-gcc'
cpp = '$XTOOLS/bin/x86_64-linux-musl-g++'
ar = '$XTOOLS/bin/x86_64-linux-musl-ar'
strip = '$XTOOLS/bin/x86_64-linux-musl-strip'
pkg-config = '$GUIHOST/bin/x86_64-linux-musl-pkg-config'
wayland-scanner = '$GUIHOST/bin/wayland-scanner'

[built-in options]
c_args = ['-Os', '-I$GUISYS/usr/include']
cpp_args = ['-Os', '-I$GUISYS/usr/include']
c_link_args = ['-L$GUISYS/usr/lib', '-Wl,-rpath,/usr/lib', '-Wl,-rpath-link,$GUISYS/usr/lib']
cpp_link_args = ['-L$GUISYS/usr/lib', '-Wl,-rpath,/usr/lib', '-Wl,-rpath-link,$GUISYS/usr/lib']

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF

echo "=== 1/6 wayland-base (libxml2, libffi, expat, wayland 1.23.0, wayland-protocols) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libwayland-server.so.0" ] || ! pkg_done "wayland-base-*.zpkg"; then
  ST=$(mktemp -d)
  mkdir -p "$ST/usr/lib"
  cp -a "$GUISYS/usr/lib/"libffi.so* "$ST/usr/lib/"
  cp -a "$GUISYS/usr/lib/"libexpat.so* "$ST/usr/lib/"

  rm -rf "$GUIBLD/libxml2" && mkdir -p "$GUIBLD/libxml2"
  tar -xf "$SRC/libxml2-2.13.5.tar.xz" -C "$GUIBLD/libxml2"
  (
    cd "$GUIBLD/libxml2/libxml2-2.13.5"
    CC=x86_64-linux-musl-gcc PKG_CONFIG=x86_64-linux-musl-pkg-config CPPFLAGS="-I$GUISYS/usr/include" CFLAGS="-Os -I$GUISYS/usr/include" LDFLAGS="-L$GUISYS/usr/lib -Wl,-rpath,/usr/lib -Wl,-rpath-link,$GUISYS/usr/lib" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr \
        --enable-shared --disable-static --without-python --without-lzma --without-icu --without-zlib
    make -j"$(nproc)"
    make DESTDIR="$GUISYS" install
    make DESTDIR="$ST" install
  )
  rm -f "$GUISYS/usr/lib/"*.la "$ST/usr/lib/"*.la

  rm -rf "$GUIBLD/wayland" && mkdir -p "$GUIBLD/wayland"
  tar -xf "$SRC/wayland-1.23.0.tar.xz" -C "$GUIBLD/wayland"
  meson setup "$GUIBLD/wayland/build" "$GUIBLD/wayland/wayland-1.23.0" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr \
    -Dlibraries=true -Dscanner=false -Ddocumentation=false -Dtests=false -Ddtd_validation=true
  ninja -C "$GUIBLD/wayland/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/wayland/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/wayland/build" install

  rm -rf "$GUIBLD/wayland_protocols" && mkdir -p "$GUIBLD/wayland_protocols"
  tar -xf "$SRC/wayland-protocols-1.38.tar.xz" -C "$GUIBLD/wayland_protocols"
  meson setup "$GUIBLD/wayland_protocols/build" "$GUIBLD/wayland_protocols/wayland-protocols-1.38" \
    --cross-file "$CROSS_INI" --prefix=/usr -Dtests=false
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/wayland_protocols/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/wayland_protocols/build" install

  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/pkgconfig" "$ST/usr/share/doc" "$ST/usr/share/gtk-doc" "$ST/usr/share/man" "$ST/usr/lib/cmake" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/wayland-base-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    wayland-base "1.23.0" "$ST" "Wayland 1.23.0 runtime libraries, protocols, libffi & libxml2" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 2/6 zyreca-input-seat (seatd, libudev-zero, mtdev, libevdev, libinput, xkbcommon) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libinput.so.10" ] || ! pkg_done "zyreca-input-seat-*.zpkg"; then
  ST=$(mktemp -d)

  # seatd 0.9.1
  rm -rf "$GUIBLD/seatd" && mkdir -p "$GUIBLD/seatd"
  tar -xf "$SRC/seatd-0.9.1.tar.gz" -C "$GUIBLD/seatd"
  meson setup "$GUIBLD/seatd/build" "$GUIBLD/seatd/seatd-0.9.1" \
    --cross-file "$CROSS_INI" --prefix=/usr --sbindir=sbin \
    -Dexamples=disabled -Dman-pages=disabled -Dserver=enabled -Dlibseat-seatd=enabled -Dlibseat-builtin=enabled
  ninja -C "$GUIBLD/seatd/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/seatd/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/seatd/build" install

  # libudev-zero 1.0.3 (patched for musl single-pass safe device scan & bounds safety)
  rm -rf "$GUIBLD/libudev" && mkdir -p "$GUIBLD/libudev"
  tar -xf "$SRC/libudev-zero-1.0.3.tar.gz" -C "$GUIBLD/libudev"
  python3 - "$GUIBLD/libudev/libudev-zero-1.0.3" << 'PY'
import pathlib, sys
d = pathlib.Path(sys.argv[1])

dev_c = d / "udev_device.c"
s = dev_c.read_text()
s = s.replace(
    "    path = syspath + 5;",
    "    if (strlen(syspath) <= 5) { free(syspath); return NULL; }\n    path = syspath + 5;"
)
s = s.replace(
"""    len = readlink(path, link, sizeof(link));

    if (len == -1) {
        return NULL;
    }

    link[len] = '\\0';
    return strdup(strrchr(link, '/') + 1);""",
"""    len = readlink(path, link, sizeof(link) - 1);

    if (len <= 0) {
        return NULL;
    }

    link[len] = '\\0';
    char *slash = strrchr(link, '/');
    return strdup(slash ? slash + 1 : link);"""
)
s = s.replace(
    "        line[strlen(line) - 1] = '\\0';",
    "        size_t slen = strlen(line); if (slen > 0 && line[slen - 1] == '\\n') line[slen - 1] = '\\0';"
)
s = s.replace(
    "    sysname = strrchr(path, '/') + 1;",
    "    char *sys_slash = strrchr(path, '/'); sysname = sys_slash ? sys_slash + 1 : path;"
)
s = s.replace(
    "    else if (test_bit(ev_bits, EV_ABS)) {",
    "    if (test_bit(ev_bits, EV_ABS)) {"
)
dev_c.write_text(s)

enum_c = d / "udev_enumerate.c"
es = enum_c.read_text()
old_scan = """static int scan_devices(struct udev_enumerate *udev_enumerate, const char *path)
{
    struct udev_enumerate_thread *thread;
    pthread_mutex_t mutex;
    int i, cnt, ret = 1;
    struct dirent **de;

    cnt = scandir(path, &de, filter_dot, NULL);

    if (cnt == -1) {
        return 0;
    }

    thread = calloc(cnt, sizeof(*thread));

    if (!thread) {
        ret = 0;
        goto free_de;
    }

    pthread_mutex_init(&mutex, NULL);

    for (i = 0; i < cnt; i++) {
        thread[i].mutex = &mutex;
        thread[i].udev_enumerate = udev_enumerate;

        snprintf(thread[i].path, sizeof(thread[i].path), "%s/%s", path, de[i]->d_name);

        if (pthread_create(&thread[i].thread, NULL, add_device, &thread[i]) != 0) {
            ret = 0;
            break;
        }
    }

    for (i = 0; i < cnt; i++) {
        pthread_join(thread[i].thread, NULL);
    }

    free(thread);
    pthread_mutex_destroy(&mutex);

free_de:
    for (i = 0; i < cnt; i++) {
        free(de[i]);
    }

    free(de);
    return ret;
}"""
new_scan = """static int scan_devices(struct udev_enumerate *udev_enumerate, const char *path)
{
    struct udev_enumerate_thread *item;
    pthread_mutex_t mutex;
    int i, cnt;
    struct dirent **de;

    cnt = scandir(path, &de, filter_dot, NULL);

    if (cnt == -1) {
        return 0;
    }

    item = calloc(1, sizeof(*item));
    if (!item) {
        for (i = 0; i < cnt; i++) free(de[i]);
        free(de);
        return 0;
    }

    pthread_mutex_init(&mutex, NULL);
    item->mutex = &mutex;
    item->udev_enumerate = udev_enumerate;

    for (i = 0; i < cnt; i++) {
        snprintf(item->path, sizeof(item->path), "%s/%s", path, de[i]->d_name);
        add_device(item);
        free(de[i]);
    }

    free(item);
    pthread_mutex_destroy(&mutex);
    free(de);
    return 1;
}"""
assert old_scan in es, "scan_devices pattern mismatch in udev_enumerate.c"
enum_c.write_text(es.replace(old_scan, new_scan))
PY
  (
    cd "$GUIBLD/libudev/libudev-zero-1.0.3"
    make CC=x86_64-linux-musl-gcc AR=x86_64-linux-musl-ar PREFIX=/usr LIBDIR=/usr/lib CFLAGS="-Os" all libudev.pc
    make PREFIX=/usr LIBDIR=/usr/lib DESTDIR="$GUISYS" install-shared
    make PREFIX=/usr LIBDIR=/usr/lib DESTDIR="$ST" install-shared
  )

  # mtdev 1.1.7
  rm -rf "$GUIBLD/mtdev" && mkdir -p "$GUIBLD/mtdev"
  tar -xf "$SRC/mtdev-1.1.7.tar.bz2" -C "$GUIBLD/mtdev"
  cp -f /mnt/g/CustomOS-Research/source/dev/config.sub "$GUIBLD/mtdev/mtdev-1.1.7/config-aux/config.sub"
  (
    cd "$GUIBLD/mtdev/mtdev-1.1.7"
    CC=x86_64-linux-musl-gcc CFLAGS="-Os" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --enable-shared --disable-static
    make -j"$(nproc)"
    make DESTDIR="$GUISYS" install
    make DESTDIR="$ST" install
  )
  rm -f "$GUISYS/usr/lib/"*.la "$ST/usr/lib/"*.la

  # libevdev 1.13.3
  rm -rf "$GUIBLD/libevdev" && mkdir -p "$GUIBLD/libevdev"
  tar -xf "$SRC/libevdev-1.13.3.tar.xz" -C "$GUIBLD/libevdev"
  meson setup "$GUIBLD/libevdev/build" "$GUIBLD/libevdev/libevdev-1.13.3" \
    --cross-file "$CROSS_INI" --prefix=/usr -Dtests=disabled -Ddocumentation=disabled
  ninja -C "$GUIBLD/libevdev/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/libevdev/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/libevdev/build" install

  # libinput 1.27.1
  rm -rf "$GUIBLD/libinput" && mkdir -p "$GUIBLD/libinput"
  tar -xf "$SRC/libinput-1.27.1.tar.gz" -C "$GUIBLD/libinput"
  meson setup "$GUIBLD/libinput/build" "$GUIBLD/libinput/libinput-1.27.1" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Ddocumentation=false -Dtests=false -Ddebug-gui=false -Dlibwacom=false -Dudev-dir=/usr/lib/udev
  ninja -C "$GUIBLD/libinput/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/libinput/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/libinput/build" install

  # xkeyboard-config 2.43
  rm -rf "$GUIBLD/xkbcfg" && mkdir -p "$GUIBLD/xkbcfg"
  tar -xf "$SRC/xkeyboard-config-2.43.tar.xz" -C "$GUIBLD/xkbcfg"
  meson setup "$GUIBLD/xkbcfg/build" "$GUIBLD/xkbcfg/xkeyboard-config-2.43" \
    --cross-file "$CROSS_INI" --prefix=/usr
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/xkbcfg/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/xkbcfg/build" install

  # libxkbcommon 1.7.0
  rm -rf "$GUIBLD/xkbcommon" && mkdir -p "$GUIBLD/xkbcommon"
  tar -xf "$SRC/libxkbcommon-1.7.0.tar.xz" -C "$GUIBLD/xkbcommon"
  meson setup "$GUIBLD/xkbcommon/build" "$GUIBLD/xkbcommon/libxkbcommon-1.7.0" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr \
    -Dxkb-config-root=/usr/share/X11/xkb -Dx-locale-root=/usr/share/X11/locale \
    -Denable-x11=false -Denable-docs=false -Denable-wayland=true -Denable-xkbregistry=true
  ninja -C "$GUIBLD/xkbcommon/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/xkbcommon/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/xkbcommon/build" install

  mkdir -p "$ST/usr/sbin"
  ln -sf ../bin/seatd "$ST/usr/sbin/seatd"
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/pkgconfig" "$ST/usr/share/man" "$ST/usr/share/locale" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/zyreca-input-seat-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-input-seat "0.5.2" "$ST" "seatd, libudev-zero, libevdev, libinput & libxkbcommon input stack" "wayland-base" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 3/6 gui-drm (libpciaccess 0.18.1, libdrm 2.4.124, pixman 0.44.2) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libdrm.so.2" ] || ! pkg_done "gui-drm-*.zpkg"; then
  ST=$(mktemp -d)

  rm -rf "$GUIBLD/pciaccess" && mkdir -p "$GUIBLD/pciaccess"
  tar -xf "$SRC/libpciaccess-0.18.1.tar.xz" -C "$GUIBLD/pciaccess"
  meson setup "$GUIBLD/pciaccess/build" "$GUIBLD/pciaccess/libpciaccess-0.18.1" \
    --cross-file "$CROSS_INI" --prefix=/usr -Dzlib=enabled
  ninja -C "$GUIBLD/pciaccess/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/pciaccess/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/pciaccess/build" install

  rm -rf "$GUIBLD/libdrm" && mkdir -p "$GUIBLD/libdrm"
  tar -xf "$SRC/libdrm-2.4.124.tar.xz" -C "$GUIBLD/libdrm"
  meson setup "$GUIBLD/libdrm/build" "$GUIBLD/libdrm/libdrm-2.4.124" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Dudev=true -Dvalgrind=disabled -Dman-pages=disabled -Dtests=false -Dinstall-test-programs=false
  ninja -C "$GUIBLD/libdrm/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/libdrm/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/libdrm/build" install

  rm -rf "$GUIBLD/pixman" && mkdir -p "$GUIBLD/pixman"
  tar -xf "$SRC/pixman-0.44.2.tar.gz" -C "$GUIBLD/pixman"
  meson setup "$GUIBLD/pixman/build" "$GUIBLD/pixman/pixman-0.44.2" \
    --cross-file "$CROSS_INI" --prefix=/usr -Dtests=disabled -Ddemos=disabled
  ninja -C "$GUIBLD/pixman/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/pixman/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/pixman/build" install

  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/man" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/gui-drm-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    gui-drm "2.4.124" "$ST" "libdrm, libpciaccess & pixman GPU/2D acceleration libs" "musl-libc" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 4/6 mesa-dri (Mesa 24.3.4 EGL/GLES2/GBM: iris, crocus, virgl, softpipe) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libEGL.so.1" ] || ! pkg_done "mesa-dri-*.zpkg"; then
  ST=$(mktemp -d)
  rm -rf "$GUIBLD/mesa" && mkdir -p "$GUIBLD/mesa"
  tar -xf "$SRC/mesa-24.3.4.tar.xz" -C "$GUIBLD/mesa"
  meson setup "$GUIBLD/mesa/build" "$GUIBLD/mesa/mesa-24.3.4" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr -Dbuildtype=release \
    -Dplatforms=wayland \
    -Dgallium-drivers=softpipe,virgl,crocus,nouveau \
    -Dvulkan-drivers= \
    -Dglx=disabled \
    -Dllvm=disabled \
    -Dgles1=disabled -Dgles2=enabled \
    -Degl=enabled -Dgbm=enabled -Dopengl=true -Dshared-glapi=enabled \
    -Dzstd=disabled -Dlibunwind=disabled -Dlmsensors=disabled -Dvalgrind=disabled
  ninja -C "$GUIBLD/mesa/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/mesa/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/mesa/build" install
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/mesa-dri-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    mesa-dri "24.3.4" "$ST" "Mesa 24.3.4 OpenGL ES 2.0 / EGL / GBM GPU drivers (iris, crocus, virgl, softpipe)" "wayland-base,zyreca-input-seat,gui-drm" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 5/6 zyreca-fonts-cairo (libpng, freetype, fontconfig, DejaVu fonts, cairo, fcft) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libcairo.so.2" ] || ! pkg_done "zyreca-fonts-cairo-*.zpkg"; then
  ST=$(mktemp -d)

  rm -rf "$GUIBLD/libpng" && mkdir -p "$GUIBLD/libpng"
  tar -xf "$SRC/libpng-1.6.45.tar.xz" -C "$GUIBLD/libpng"
  (
    cd "$GUIBLD/libpng/libpng-1.6.45"
    CC=x86_64-linux-musl-gcc PKG_CONFIG=x86_64-linux-musl-pkg-config CPPFLAGS="-I$GUISYS/usr/include" CFLAGS="-Os -I$GUISYS/usr/include" LDFLAGS="-L$GUISYS/usr/lib -Wl,-rpath,/usr/lib -Wl,-rpath-link,$GUISYS/usr/lib" \
      ./configure --host=x86_64-linux-musl --build=x86_64-pc-linux-gnu --prefix=/usr --enable-shared --disable-static
    make -j"$(nproc)"
    make DESTDIR="$GUISYS" install
    make DESTDIR="$ST" install
  )
  rm -f "$GUISYS/usr/lib/"*.la "$ST/usr/lib/"*.la

  rm -rf "$GUIBLD/freetype" && mkdir -p "$GUIBLD/freetype"
  tar -xf "$SRC/freetype-2.13.3.tar.xz" -C "$GUIBLD/freetype"
  meson setup "$GUIBLD/freetype/build" "$GUIBLD/freetype/freetype-2.13.3" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Dharfbuzz=disabled -Dbrotli=disabled -Dbzip2=disabled -Dzlib=enabled -Dpng=enabled
  ninja -C "$GUIBLD/freetype/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/freetype/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/freetype/build" install

  rm -rf "$GUIBLD/fontconfig" && mkdir -p "$GUIBLD/fontconfig"
  tar -xf "$SRC/fontconfig-2.15.0.tar.xz" -C "$GUIBLD/fontconfig"
  meson setup "$GUIBLD/fontconfig/build" "$GUIBLD/fontconfig/fontconfig-2.15.0" \
    --cross-file "$CROSS_INI" --prefix=/usr --sysconfdir=/etc --localstatedir=/var \
    -Ddoc=disabled -Dtests=disabled -Dtools=enabled -Dnls=disabled
  ninja -C "$GUIBLD/fontconfig/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/fontconfig/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/fontconfig/build" install

  # Install DejaVu Sans & Sans Mono crisp TTF UI/terminal fonts cleanly
  mkdir -p "$GUIBLD/fonts" "$ST/usr/share/fonts/TTF" "$GUISYS/usr/share/fonts/TTF"
  tar -xf "$SRC/dejavu-fonts-ttf-2.37.tar.bz2" -C "$GUIBLD/fonts"
  cp "$GUIBLD/fonts/dejavu-fonts-ttf-2.37/ttf/"DejaVuSans{,-Bold,Mono,Mono-Bold}.ttf "$ST/usr/share/fonts/TTF/"
  cp "$GUIBLD/fonts/dejavu-fonts-ttf-2.37/ttf/"DejaVuSans{,-Bold,Mono,Mono-Bold}.ttf "$GUISYS/usr/share/fonts/TTF/"

  rm -rf "$GUIBLD/cairo" && mkdir -p "$GUIBLD/cairo"
  tar -xf "$SRC/cairo-1.18.2.tar.xz" -C "$GUIBLD/cairo"
  meson setup "$GUIBLD/cairo/build" "$GUIBLD/cairo/cairo-1.18.2" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Dfreetype=enabled -Dfontconfig=enabled -Dpng=enabled -Dzlib=enabled \
    -Dxcb=disabled -Dxlib=disabled -Dglib=disabled -Dspectre=disabled -Dtests=disabled -Dsymbol-lookup=disabled
  ninja -C "$GUIBLD/cairo/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/cairo/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/cairo/build" install

  rm -rf "$GUIBLD/tllist" && mkdir -p "$GUIBLD/tllist"
  tar -xf "$SRC/tllist-1.1.0.tar.gz" -C "$GUIBLD/tllist"
  meson setup "$GUIBLD/tllist/build" "$GUIBLD/tllist/tllist" --cross-file "$CROSS_INI" --prefix=/usr
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/tllist/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/tllist/build" install

  rm -rf "$GUIBLD/utf8proc" && mkdir -p "$GUIBLD/utf8proc"
  tar -xf "$SRC/utf8proc-2.10.0.tar.gz" -C "$GUIBLD/utf8proc"
  (
    cd "$GUIBLD/utf8proc/utf8proc-2.10.0"
    make -j"$(nproc)" CC=x86_64-linux-musl-gcc AR=x86_64-linux-musl-ar prefix=/usr
    make prefix=/usr DESTDIR="$GUISYS" install
    make prefix=/usr DESTDIR="$ST" install
  )

  rm -rf "$GUIBLD/fcft" && mkdir -p "$GUIBLD/fcft"
  tar -xf "$SRC/fcft-3.1.9.tar.gz" -C "$GUIBLD/fcft"
  meson setup "$GUIBLD/fcft/build" "$GUIBLD/fcft/fcft" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Dgrapheme-shaping=disabled -Drun-shaping=disabled -Dexamples=false -Ddocs=disabled -Dsvg-backend=none
  ninja -C "$GUIBLD/fcft/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/fcft/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/fcft/build" install

  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/doc" "$ST/usr/share/man" "$ST/usr/share/gettext" "$ST/usr/share/aclocal" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/zyreca-fonts-cairo-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-fonts-cairo "1.18.2" "$ST" "Cairo 1.18, FreeType, Fontconfig, DejaVu fonts & fcft UI text stack" "wayland-base,gui-drm" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 6/6 pipewire (1.2.7 modular audio engine + ALSA routing) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/bin/pipewire" ] || ! pkg_done "pipewire-*.zpkg"; then
  ST=$(mktemp -d)
  rm -rf "$GUIBLD/pipewire" && mkdir -p "$GUIBLD/pipewire"
  tar -xf "$SRC/pipewire-1.2.7.tar.bz2" -C "$GUIBLD/pipewire"
  meson setup "$GUIBLD/pipewire/build" "$GUIBLD/pipewire/pipewire-1.2.7" \
    --cross-file "$CROSS_INI" --prefix=/usr \
    -Ddbus=disabled -Dudev=disabled -Dsystemd=disabled -Dselinux=disabled \
    -Dflatpak=disabled -Dgsettings=disabled -Dgsettings-pulse-schema=disabled \
    -Dalsa=enabled -Dpipewire-alsa=enabled -Dcompress-offload=disabled -Dpipewire-jack=disabled -Djack=disabled \
    -Dlibcamera=disabled -Dbluez5=disabled -Dsdl2=disabled -Dsndfile=disabled \
    -Dgstreamer=disabled -Dvulkan=disabled -Dv4l2=disabled -Dpw-cat=disabled \
    -Dsession-managers=[] -Dexamples=disabled -Dtests=disabled -Dinstalled_tests=disabled
  ninja -C "$GUIBLD/pipewire/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/pipewire/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/pipewire/build" install
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" "$ST/usr/share/man" "$ST/usr/share/doc" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/pipewire-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    pipewire "1.2.7" "$ST" "PipeWire 1.2.7 low-latency audio routing daemon & ALSA bridge" "alsa-utils" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== Milestone 3A GUI base build complete ==="
ls -lh "$REPO_DIR/packages" | grep -E 'wayland|input-seat|gui-drm|mesa|fonts-cairo|pipewire' || true
