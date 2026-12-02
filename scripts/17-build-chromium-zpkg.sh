#!/usr/bin/env bash
set -euo pipefail

# Build a self-contained musl 1.2.5 Wayland Chromium .zpkg for ZyrecaOS (hosted on GitHub Releases)
# Uses ZyrecaOS native musl, Mesa/DRM/GBM, Wayland, Cairo, FreeType, Fontconfig, PipeWire & ALSA,
# while bundling Chromium + GTK3 + NSS + DBus + ICU + FFmpeg + X11 runtime libs cleanly under /opt/chromium.

ALPINE_BRANCH="${ALPINE_BRANCH:-v3.21}"
ALPINE_MIRROR="${ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine/${ALPINE_BRANCH}}"
WORK="${WORK:-$HOME/linux-os}"
CWORK="$WORK/chromium_build"
CACHE="$CWORK/apks"
OUT_REPO="${OUT_REPO:-/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/release_repo}"

mkdir -p "$CACHE" "$OUT_REPO/packages"

echo "=== 1/4 Resolving Alpine ${ALPINE_BRANCH} musl Chromium dependency set ==="
curl -fsSL --connect-timeout 15 "${ALPINE_MIRROR}/main/x86_64/APKINDEX.tar.gz" -o "$CWORK/main_APKINDEX.tar.gz"
curl -fsSL --connect-timeout 15 "${ALPINE_MIRROR}/community/x86_64/APKINDEX.tar.gz" -o "$CWORK/comm_APKINDEX.tar.gz"

ST="$CWORK/stage"
RAW="$CWORK/raw"
rm -rf "$ST" "$RAW"
mkdir -p "$ST/opt/chromium/lib" "$ST/opt/chromium/bin" "$ST/opt/chromium/share" \
         "$ST/usr/bin" "$ST/usr/lib" "$ST/lib" "$ST/usr/share/applications" "$RAW"

python3 - "$CWORK" "$ALPINE_MIRROR" "$CACHE" << 'PY'
import pathlib, sys, tarfile, urllib.request

cwork = pathlib.Path(sys.argv[1])
mirror = sys.argv[2]
cache = pathlib.Path(sys.argv[3])

pkgs = {}
for sub, fn in [("main", "main_APKINDEX.tar.gz"), ("community", "comm_APKINDEX.tar.gz")]:
    tf = tarfile.open(cwork / fn, "r:gz")
    txt = tf.extractfile("APKINDEX").read().decode("utf-8", "replace")
    for blk in txt.split("\n\n"):
        if not blk.strip():
            continue
        d = {}
        for ln in blk.splitlines():
            if ":" in ln:
                k, v = ln.split(":", 1)
                d[k] = v
        name = d.get("P")
        if name:
            entry = (sub, d)
            pkgs[name] = entry
            for prov in d.get("p", "").split():
                pn = prov.split("=")[0].split("<")[0].split(">")[0]
                pkgs.setdefault(pn, entry)

# Packages already provided natively by ZyrecaOS Desktop (or heavy GPU/LLVM bloat not needed cleanly)
SKIP_PKGS = {
    "musl", "busybox", "busybox-binsh", "/bin/sh",
    "mesa", "mesa-dri-gallium", "mesa-gbm", "mesa-glapi", "mesa-egl", "mesa-gles",
    "llvm19-libs", "llvm18-libs", "eudev-libs", "udev", "libudev-zero",
    "wayland-libs-client", "wayland-libs-cursor", "wayland-libs-egl", "wayland-libs-server",
    "libdrm", "libxkbcommon", "xkeyboard-config", "pixman",
    "cairo", "cairo-gobject", "fontconfig", "freetype", "libpng",
    "expat", "libffi", "libxml2", "zlib", "xz-libs", "libgcc", "libstdc++",
    "alsa-lib", "pipewire-libs",
    "xdg-utils", "gtk-update-icon-cache",
}
# Note: cairo-gobject is needed by librsvg/gtk3 if ZyrecaOS cairo didn't ship gobject! Wait: check gtk3 deps.
# Keep cairo-gobject ONLY? Better: let's NOT skip cairo-gobject or glib/pango/harfbuzz/gdk-pixbuf!
SKIP_PKGS.discard("cairo-gobject")

SEEDS = [
    "chromium", "dbus", "dbus-libs", "gtk+3.0", "nss", "nspr",
    "at-spi2-core", "cairo-gobject", "pango", "harfbuzz", "gdk-pixbuf",
    "font-opensans", "icu-data-full", "adwaita-icon-theme", "hicolor-icon-theme",
]

seen = set()
stack = list(SEEDS)
selected = []

while stack:
    cur = stack.pop()
    if cur in seen or cur in SKIP_PKGS:
        continue
    if cur not in pkgs:
        continue
    sub, info = pkgs[cur]
    pname = info["P"]
    if pname in seen or pname in SKIP_PKGS:
        continue
    seen.add(pname)
    selected.append((sub, pname, info["V"], int(info.get("S", 0))))
    for dep in info.get("D", "").split():
        if dep.startswith("!"):
            continue
        dn = dep.split("=")[0].split("<")[0].split(">")[0].split("~")[0]
        if dn not in seen and dn not in SKIP_PKGS:
            stack.append(dn)

selected.sort()
manifest = []
total_b = 0
for sub, pname, ver, sz in selected:
    total_b += sz
    apk_name = f"{pname}-{ver}.apk"
    dest = cache / apk_name
    if not dest.exists() or dest.stat().st_size == 0:
        url = f"{mirror}/{sub}/x86_64/{apk_name}"
        print(f"  + Downloading {apk_name} ({sz/1048576:.2f} MiB)...")
        urllib.request.urlretrieve(url, dest)
    manifest.append(str(dest))

print(f"Selected {len(selected)} Alpine packages (compressed download: {total_b/1048576:.1f} MiB)")
(cwork / "apks_list.txt").write_text("\n".join(manifest) + "\n")
(cwork / "chromium_ver.txt").write_text(pkgs["chromium"][1]["V"].split("-r")[0])
PY

CHROMIUM_VER=$(cat "$CWORK/chromium_ver.txt")
echo "=== 2/4 Extracting & assembling self-contained Chromium $CHROMIUM_VER into /opt/chromium ==="
while IFS= read -r apk; do
  [ -f "$apk" ] || continue
  gzip -dc "$apk" | tar -xf - -C "$RAW"
done < "$CWORK/apks_list.txt"

rm -f "$RAW"/.PKGINFO "$RAW"/.SIGN.* "$RAW"/.pre-* "$RAW"/.post-* "$RAW"/.trigger 2>/dev/null || true

# Copy Chromium app directory cleanly
cp -a "$RAW/usr/lib/chromium" "$ST/opt/chromium/app"

# Copy non-colliding shared libraries + GTK/GDK-Pixbuf/Pango/DBus modules cleanly into /opt/chromium/lib
# Preserve symlinks and exclude libraries natively shipped cleanly by ZyrecaOS /usr/lib
mkdir -p "$ST/opt/chromium/lib"
python3 - "$RAW" "$ST/opt/chromium" << 'PY'
import os, pathlib, shutil, sys

raw = pathlib.Path(sys.argv[1])
opt = pathlib.Path(sys.argv[2])

SKIP_PREFIXES = (
    "libc.musl-", "ld-musl-", "libz.so", "libgcc_s.so", "libstdc++.so",
    "libexpat.so", "libffi.so", "libxml2.so", "libdrm", "libgbm.so", "libEGL", "libGL",
    "libwayland-", "libxkbcommon", "libpixman-", "libfontconfig.so", "libfreetype.so",
    "libpng16.so", "libudev.so", "libasound.so", "libpipewire-",
    "libcrypto.so", "libssl.so",
)

lib_src = raw / "usr/lib"
lib_dst = opt / "lib"
for entry in lib_src.iterdir():
    name = entry.name
    if name in ("chromium", "pkgconfig", "cmake", "python3.12"):
        continue
    if any(name.startswith(p) for p in SKIP_PREFIXES):
        continue
    dst = lib_dst / name
    if entry.is_symlink():
        os.symlink(os.readlink(entry), dst)
    elif entry.is_dir():
        shutil.copytree(entry, dst, symlinks=True, dirs_exist_ok=True)
    else:
        shutil.copy2(entry, dst)

# Also copy /lib/lib*.so* from Alpine (e.g., libz.so / libuuid / etc. if not skipped)
root_lib_src = raw / "lib"
if root_lib_src.exists():
    for entry in root_lib_src.iterdir():
        name = entry.name
        if any(name.startswith(p) for p in SKIP_PREFIXES):
            continue
        dst = lib_dst / name
        if not dst.exists():
            if entry.is_symlink():
                os.symlink(os.readlink(entry), dst)
            elif entry.is_file():
                shutil.copy2(entry, dst)

for sub in ("dbus-1", "glib-2.0", "icons", "themes", "mime", "fonts", "icu", "X11", "p11-kit"):
    sdir = raw / "usr/share" / sub
    if sdir.exists():
        shutil.copytree(sdir, opt / "share" / sub, symlinks=True, dirs_exist_ok=True)

for bin_name in ("dbus-daemon", "dbus-launch", "dbus-uuidgen", "gdk-pixbuf-query-loaders", "glib-compile-schemas"):
    bp = raw / "usr/bin" / bin_name
    if bp.exists():
        shutil.copy2(bp, opt / "bin" / bin_name)
PY

# Bundle Alpine libexpat/libxml2/cairo-gobject check: ZyrecaOS cairo may omit libcairo-gobject.so.2!
# Copy Alpine's libcairo-gobject.so.2* explicitly (uses ZyrecaOS libcairo.so.2 cleanly!)
cp -a "$RAW/usr/lib/libcairo-gobject.so"* "$ST/opt/chromium/lib/" 2>/dev/null || true
# Also copy Alpine libxml2.so.2* ONLY if ZyrecaOS has different soname; ZyrecaOS already has libxml2.so.2!
# Keep Alpine /etc/fonts & machine-id support non-destructive; generate gdk-pixbuf loaders.cache cleanly
if [ -d "$ST/opt/chromium/lib/gdk-pixbuf-2.0/2.10.0/loaders" ]; then
  cat > "$ST/opt/chromium/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache" << 'EOF'
# Generated loader paths updated dynamically at first run if needed
EOF
  # Generate accurate cache using paths mapped under /opt/chromium/lib/gdk-pixbuf-2.0/...
  if command -v gdk-pixbuf-query-loaders >/dev/null 2>&1 || [ -x "$ST/opt/chromium/bin/gdk-pixbuf-query-loaders" ]; then
    LD_LIBRARY_PATH="$ST/opt/chromium/lib:$HOME/linux-os/gui_sys/usr/lib" \
      GDK_PIXBUF_MODULEDIR="$ST/opt/chromium/lib/gdk-pixbuf-2.0/2.10.0/loaders" \
      "$ST/opt/chromium/bin/gdk-pixbuf-query-loaders" 2>/dev/null | \
      sed "s|$ST/opt/chromium|/opt/chromium|g" > "$ST/opt/chromium/lib/gdk-pixbuf-2.0/2.10.0/loaders.cache" || true
  fi
fi

if [ -d "$ST/opt/chromium/share/glib-2.0/schemas" ]; then
  if command -v glib-compile-schemas >/dev/null 2>&1; then
    glib-compile-schemas "$ST/opt/chromium/share/glib-2.0/schemas" || true
  fi
fi

if [ -f "$ST/opt/chromium/share/dbus-1/session.conf" ]; then
  sed -i 's|/usr/share/dbus-1|/opt/chromium/share/dbus-1|g; s|/etc/dbus-1|/opt/chromium/etc/dbus-1|g' "$ST/opt/chromium/share/dbus-1/session.conf"
fi
if [ -d "$RAW/etc/dbus-1" ]; then
  mkdir -p "$ST/opt/chromium/etc"
  cp -a "$RAW/etc/dbus-1" "$ST/opt/chromium/etc/"
fi

# Ensure pulseaudio private lib (libpulsecommon-*.so) resolves without Alpine /usr/lib/pulseaudio RPATH
if [ -d "$ST/opt/chromium/lib/pulseaudio" ]; then
  for _so in "$ST/opt/chromium/lib/pulseaudio/"*.so*; do
    [ -e "$_so" ] || continue
    ln -sf "pulseaudio/$(basename "$_so")" "$ST/opt/chromium/lib/$(basename "$_so")"
  done
fi

# Expose ICU data (/usr/share/icu/74.2/icudt74l.dat), p11-kit, and bundled fonts cleanly
mkdir -p "$ST/usr/share" "$ST/etc/fonts/conf.d"
[ -d "$ST/opt/chromium/share/icu" ] && ln -sf /opt/chromium/share/icu "$ST/usr/share/icu"
[ -d "$ST/opt/chromium/share/p11-kit" ] && ln -sf /opt/chromium/share/p11-kit "$ST/usr/share/p11-kit"
if [ -d "$ST/opt/chromium/share/fonts" ]; then
  cat > "$ST/etc/fonts/conf.d/99-chromium-fonts.conf" << 'EOF'
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/opt/chromium/share/fonts</dir>
</fontconfig>
EOF
fi

# Expose NSS PKCS#11 modules + sqlite3 in /usr/lib for NSPR/NSS dlopen() lookups (zero base-OS collisions)
for _nsslib in libsoftokn3.so libsoftokn3.so.109 libfreebl3.so libfreebl3.so.109 \
               libfreeblpriv3.so libfreeblpriv3.so.109 libnssckbi.so libnssckbi.so.109 \
               libnsssysinit.so libnsssysinit.so.109 libsqlite3.so.0; do
  if [ -e "$ST/opt/chromium/lib/$_nsslib" ]; then
    ln -sf "/opt/chromium/lib/$_nsslib" "$ST/usr/lib/$_nsslib"
  fi
done

# Ensure musl Alpine SONAME compatibility symlink (libc.musl-x86_64.so.1 -> ld-musl-x86_64.so.1)
ln -sf /usr/lib/libc.so "$ST/usr/lib/libc.musl-x86_64.so.1"
ln -sf /lib/ld-musl-x86_64.so.1 "$ST/lib/libc.musl-x86_64.so.1"

# Create Wayland-native ZyrecaOS Chromium launcher script
cat > "$ST/usr/bin/chromium" << 'EOF'
#!/bin/sh
set -eu
export PATH="/opt/chromium/bin:/usr/local/bin:/usr/bin:/bin"
export LD_LIBRARY_PATH="/opt/chromium/lib:/opt/chromium/lib/pulseaudio:/opt/chromium/app:/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SSL_CERT_FILE="${SSL_CERT_FILE:-/etc/ssl/certs/ca-certificates.crt}"
export ICU_DATA="${ICU_DATA:-/opt/chromium/share/icu/74.2}"
export XDG_DATA_DIRS="/opt/chromium/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
export XDG_CONFIG_HOME="${XDG_CONFIG_HOME:-${HOME:-/tmp}/.config}"
export GTK_THEME="${GTK_THEME:-Adwaita:dark}"
export FONTCONFIG_PATH="${FONTCONFIG_PATH:-/etc/fonts}"

# Generate gdk-pixbuf loaders cache dynamically under /tmp using native musl runtime
UID_NUM=$(id -u)
GDK_CACHE="/tmp/.zyreca-gdk-loaders-${UID_NUM}.cache"
if [ ! -s "$GDK_CACHE" ] && [ -x /opt/chromium/bin/gdk-pixbuf-query-loaders ]; then
  GDK_PIXBUF_MODULEDIR=/opt/chromium/lib/gdk-pixbuf-2.0/2.10.0/loaders \
    /opt/chromium/bin/gdk-pixbuf-query-loaders > "$GDK_CACHE" 2>/dev/null || true
fi
[ -s "$GDK_CACHE" ] && export GDK_PIXBUF_MODULE_FILE="$GDK_CACHE"

# Ensure compiled GLib/GTK schemas exist if not already precompiled in package
if [ -d /opt/chromium/share/glib-2.0/schemas ] && [ ! -s /opt/chromium/share/glib-2.0/schemas/gschemas.compiled ]; then
  if [ -w /opt/chromium/share/glib-2.0/schemas ] && [ -x /opt/chromium/bin/glib-compile-schemas ]; then
    /opt/chromium/bin/glib-compile-schemas /opt/chromium/share/glib-2.0/schemas 2>/dev/null || true
  fi
fi

# Ensure D-Bus machine-id exists
if [ ! -s /etc/machine-id ] && [ -w /etc ] && [ -x /opt/chromium/bin/dbus-uuidgen ]; then
  /opt/chromium/bin/dbus-uuidgen --ensure=/etc/machine-id 2>/dev/null || true
fi

# Start or reuse a lightweight per-user session D-Bus daemon
RT="${XDG_RUNTIME_DIR:-/tmp}"
DBUS_SOCK="${RT}/zyreca-dbus-${UID_NUM}.sock"
if [ -z "${DBUS_SESSION_BUS_ADDRESS:-}" ] && [ -x /opt/chromium/bin/dbus-daemon ]; then
  if [ ! -S "$DBUS_SOCK" ]; then
    /opt/chromium/bin/dbus-daemon --fork --address="unix:path=${DBUS_SOCK}" \
      --config-file=/opt/chromium/share/dbus-1/session.conf 2>/dev/null || true
  fi
  [ -S "$DBUS_SOCK" ] && export DBUS_SESSION_BUS_ADDRESS="unix:path=${DBUS_SOCK}"
fi

# Auto-detect sandbox & first-run flags (root requires --no-sandbox)
EXTRA_FLAGS="--no-first-run --no-default-browser-check"
if [ "$UID_NUM" = "0" ]; then
  EXTRA_FLAGS="$EXTRA_FLAGS --no-sandbox --user-data-dir=${HOME:-/root}/.config/chromium"
fi

# Force native Wayland Ozone platform when WAYLAND_DISPLAY is active
if [ -n "${WAYLAND_DISPLAY:-}" ]; then
  export GDK_BACKEND=wayland
  export OZONE_PLATFORM=wayland
  EXTRA_FLAGS="$EXTRA_FLAGS --ozone-platform=wayland --enable-features=UseOzonePlatform,WaylandWindowDecorations"
fi

# Skip slow EGL/Vulkan probe retries on software-composited displays or virtual/no-3D GPUs
if [ "${WLR_RENDERER:-}" = "pixman" ] || [ ! -e /dev/dri/renderD128 ] || \
   grep -qiE 'virtio|bochs|cirrus|qxl|vmware|simpledrm' /sys/class/drm/card*/device/uevent 2>/dev/null; then
  EXTRA_FLAGS="$EXTRA_FLAGS --disable-gpu --disable-gpu-compositing"
fi

exec /opt/chromium/app/chrome $EXTRA_FLAGS "$@"
EOF
chmod +x "$ST/usr/bin/chromium"
ln -sf /usr/bin/chromium "$ST/usr/bin/chromium-browser"

echo "=== 3/4 Building chromium-${CHROMIUM_VER}-x86_64.zpkg (for GitHub Releases) ==="
ALLOW_OVERSIZE=1 bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  chromium "$CHROMIUM_VER" "$ST" \
  "Chromium web browser (musl 1.2.5 native Wayland Ozone bundle)" \
  "zyreca-desktop" "$OUT_REPO"

PKG_FILE="$OUT_REPO/packages/chromium-${CHROMIUM_VER}-x86_64.zpkg"
(cd "$OUT_REPO/packages" && sha256sum "chromium-${CHROMIUM_VER}-x86_64.zpkg" > "chromium-${CHROMIUM_VER}-x86_64.zpkg.sha256")
echo "=== 4/4 Chromium zpkg ready for GitHub Releases ==="
ls -lh "$PKG_FILE" "${PKG_FILE}.sha256"
cat "${PKG_FILE}.sha256"
