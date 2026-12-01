#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC="${1:-/mnt/g/CustomOS-Research/source/gui}"
XTOOLS="${XTOOLS:-$WORK/xtools}"
REPO_DIR="${2:-/mnt/g/CustomOS-Research/repo/x86_64}"

GUIHOST="$WORK/gui_host"
GUISYS="$WORK/gui_sys"
GUIBLD="$WORK/gui_build"
CROSS_INI="$WORK/gui_meson_cross.ini"
NATIVE_INI="$WORK/gui_meson_native.ini"
STRIP="$XTOOLS/bin/x86_64-linux-musl-strip"
FORCE="${FORCE:-0}"

export PATH="$XTOOLS/bin:$GUIHOST/bin:$PATH"
export PKG_CONFIG_PATH="$GUIHOST/lib/x86_64-linux-gnu/pkgconfig:$GUIHOST/lib/pkgconfig:$GUIHOST/share/pkgconfig"

[ -f "$GUISYS/usr/lib/libwayland-server.so.0" ] || { echo "Run scripts/15-build-gui-base-zpkg.sh first!"; exit 1; }
[ -f "$GUISYS/usr/lib/libEGL.so.1" ] || { echo "Mesa missing in gui_sys; run 15-build-gui-base-zpkg.sh first!"; exit 1; }

strip_tree() {
  find "$1" -type f \( -name '*.so*' -o -perm -111 \) -exec "$STRIP" --strip-unneeded {} + 2>/dev/null || true
}

pkg_done() {
  [ "$FORCE" != "1" ] && compgen -G "$REPO_DIR/packages/${1}" >/dev/null
}

echo "=== 0/3 Building hwdata 0.391 (host+target) & libdisplay-info 0.2.0 ==="
if [ ! -f "$GUIHOST/share/pkgconfig/hwdata.pc" ]; then
  rm -rf "$GUIBLD/hwdata" && mkdir -p "$GUIBLD/hwdata"
  tar -xf "$SRC/hwdata-0.391.tar.gz" -C "$GUIBLD/hwdata"
  (
    cd "$GUIBLD/hwdata/hwdata-0.391"
    ./configure --prefix="$GUIHOST" --datadir="$GUIHOST/share"
    make install
  )
fi

echo "=== 1/3 wlroots 0.18.2 (DRM, libinput, GLES2 + Pixman + scene-graph) ==="
if [ "$FORCE" = "1" ] || [ ! -f "$GUISYS/usr/lib/libwlroots-0.18.so" ] || ! pkg_done "wlroots-*.zpkg"; then
  ST=$(mktemp -d)
  mkdir -p "$ST/usr/share/hwdata"
  cp "$GUIHOST/share/hwdata/pnp.ids" "$ST/usr/share/hwdata/" 2>/dev/null || true

  rm -rf "$GUIBLD/libdisplay_info" && mkdir -p "$GUIBLD/libdisplay_info"
  tar -xf "$SRC/libdisplay-info-0.2.0.tar.xz" -C "$GUIBLD/libdisplay_info"
  meson setup "$GUIBLD/libdisplay_info/build" "$GUIBLD/libdisplay_info/libdisplay-info-0.2.0" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr
  ninja -C "$GUIBLD/libdisplay_info/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/libdisplay_info/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/libdisplay_info/build" install

  rm -rf "$GUIBLD/wlroots" && mkdir -p "$GUIBLD/wlroots"
  tar -xf "$SRC/wlroots-0.18.2.tar.gz" -C "$GUIBLD/wlroots"
  meson setup "$GUIBLD/wlroots/build" "$GUIBLD/wlroots/wlroots-0.18.2" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr \
    -Dbackends=drm,libinput -Drenderers=gles2 -Dallocators=gbm -Dsession=enabled \
    -Dxwayland=disabled -Dxcb-errors=disabled -Dcolor-management=disabled -Dlibliftoff=disabled -Dexamples=false
  ninja -C "$GUIBLD/wlroots/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/wlroots/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/wlroots/build" install
  rm -rf "$ST/usr/include" "$ST/usr/lib/pkgconfig" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/wlroots-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    wlroots "0.18.2" "$ST" "Modular Wayland compositor library (DRM/libinput/GLES2/Pixman)" "wayland-base,zyreca-input-seat,gui-drm,mesa-dri" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 2/3 foot 1.20.2 (ultra-fast GPU/SHM Wayland terminal + Zyreca config) ==="
if [ "$FORCE" = "1" ] || [ ! -x "$GUISYS/usr/bin/foot" ] || ! pkg_done "foot-*.zpkg"; then
  ST=$(mktemp -d)
  rm -rf "$GUIBLD/foot" && mkdir -p "$GUIBLD/foot"
  tar -xf "$SRC/foot-1.20.2.tar.gz" -C "$GUIBLD/foot"
  meson setup "$GUIBLD/foot/build" "$GUIBLD/foot/foot" \
    --cross-file "$CROSS_INI" --native-file "$NATIVE_INI" --prefix=/usr \
    -Ddocs=disabled -Dtests=false -Dgrapheme-clustering=disabled -Dime=false -Dutmp-backend=none -Dthemes=false -Dterminfo=disabled
  ninja -C "$GUIBLD/foot/build"
  DESTDIR="$GUISYS" ninja -C "$GUIBLD/foot/build" install
  DESTDIR="$ST" ninja -C "$GUIBLD/foot/build" install

  mkdir -p "$ST/etc/xdg/foot"
  cat > "$ST/etc/xdg/foot/foot.ini" << 'EOF'
[main]
font=DejaVu Sans Mono:size=10
pad=10x8
term=xterm-256color

[cursor]
style=block
color=0a0a0a c6f432

[colors]
background=0d0d0f
foreground=f2f2f2
alpha=0.95
regular0=18181b
regular1=f87171
regular2=c6f432
regular3=facc15
regular4=60a5fa
regular5=c084fc
regular6=22d3ee
regular7=e4e4e7
bright0=52525b
bright1=fca5a5
bright2=d9f99d
bright3=fde047
bright4=93c5fd
bright5=d8b4fe
bright6=67e8f9
bright7=ffffff
EOF
  rm -rf "$ST/usr/share/doc" "$ST/usr/share/man" "$ST/usr/share/zsh" "$ST/usr/share/fish" "$ST/usr/share/bash-completion" 2>/dev/null || true
  strip_tree "$ST"
  rm -f "$REPO_DIR/packages"/foot-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    foot "1.20.2" "$ST" "Fast native Wayland terminal emulator (Zyreca dark + lime theme)" "wayland-base,zyreca-input-seat,zyreca-fonts-cairo" "$REPO_DIR"
  rm -rf "$ST"
fi

echo "=== 3/3 Custom ZyrecaOS Desktop Compositor & Shell (zyreca-wm, zyreca-bar, zyreca-dock, zyreca-launcher) ==="
make -C /mnt/g/CustomOS-Research/src/desktop clean
make -C /mnt/g/CustomOS-Research/src/desktop WORK="$WORK" OUT_DIR="$WORK/desktop_bin"

ST=$(mktemp -d)
mkdir -p "$ST/usr/bin"
cp "$WORK/desktop_bin/zyreca-wm" "$ST/usr/bin/"
cp "$WORK/desktop_bin/zyreca-bar" "$ST/usr/bin/"
cp "$WORK/desktop_bin/zyreca-dock" "$ST/usr/bin/"
cp "$WORK/desktop_bin/zyreca-launcher" "$ST/usr/bin/"
cp /mnt/g/CustomOS-Research/src/desktop/zyreca-session "$ST/usr/bin/zyreca-session"
chmod +x "$ST/usr/bin/"*
ln -sf /usr/bin/zyreca-session "$ST/usr/bin/startgui"

rm -rf "$REPO_DIR/packages"/zyreca-desktop-*.zpkg
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  zyreca-desktop "0.5.0" "$ST" "ZyrecaOS custom Wayland compositor (zyreca-wm), top bar, dock, launcher & PipeWire desktop" "wlroots,foot,pipewire" "$REPO_DIR"
rm -rf "$ST"

echo "=== Milestone 3B+3C packages complete ==="
ls -lh "$REPO_DIR/packages" | grep -E 'wlroots|foot|zyreca-desktop'
