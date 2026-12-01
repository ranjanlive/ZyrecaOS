#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
SRC_TOOLS="${1:-/mnt/g/CustomOS-Research/source/tools}"
USERLAND="${2:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"
REPO_DIR="${3:-/mnt/g/CustomOS-Research/repo/x86_64}"

BLD="$WORK/extras_build"
SYS="$WORK/musl_sysroot"
UAPI="$WORK/musl_uapi"

mkdir -p "$SRC_TOOLS" "$BLD" "$REPO_DIR/packages" "$USERLAND"

echo "=== 1/3 Fetching & compiling static htop-3.5.3 ==="
HTOP_VER="3.5.3"
HTOP_TAR="htop-${HTOP_VER}.tar.xz"
if [ ! -f "$SRC_TOOLS/$HTOP_TAR" ]; then
  curl -fL --connect-timeout 15 -o "$SRC_TOOLS/$HTOP_TAR" \
    "https://github.com/htop-dev/htop/releases/download/${HTOP_VER}/${HTOP_TAR}"
fi
(cd "$SRC_TOOLS" && sha256sum ncurses-6.6.tar.gz nano-8.7.1.tar.xz "$HTOP_TAR" > SHA256SUMS.txt)

if [ "${FORCE:-0}" = "1" ] || [ ! -x "$USERLAND/htop" ]; then
  rm -rf "$BLD/htop-$HTOP_VER"
  tar -xf "$SRC_TOOLS/$HTOP_TAR" -C "$BLD"
  (
    cd "$BLD/htop-$HTOP_VER"
    PATH="$SYS/bin:$PATH" \
    PKG_CONFIG_LIBDIR="$SYS/lib/pkgconfig" \
    CC="musl-gcc -idirafter $UAPI" \
    CFLAGS="-Os -I$SYS/include -I$SYS/include/ncursesw" \
    CPPFLAGS="-I$SYS/include -I$SYS/include/ncursesw" \
    LDFLAGS="-static -L$SYS/lib" \
    LIBS="-lncursesw" \
    ./configure --prefix=/usr --enable-static --disable-dependency-tracking \
      --enable-unicode --disable-sensors --disable-capabilities --disable-hwloc
    make -j"$(nproc)" LDFLAGS="-static -L$SYS/lib"
    strip htop
    cp htop "$USERLAND/htop"
  )
fi

ST_HTOP=$(mktemp -d)
mkdir -p "$ST_HTOP/usr/bin"
cp "$USERLAND/htop" "$ST_HTOP/usr/bin/htop"
chmod +x "$ST_HTOP/usr/bin/htop"
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  htop "$HTOP_VER" "$ST_HTOP" "Interactive static system & process monitor" "" "$REPO_DIR"
rm -rf "$ST_HTOP"

echo "=== 2/3 Packaging zyreca-tools (OTA self-update package) ==="
ST_TOOLS=$(mktemp -d)
mkdir -p "$ST_TOOLS/bin" "$ST_TOOLS/sbin"
for t in zpkg zyreca-wifi zyreca-part zyreca-install zyreca-power zyreca-user; do
  cp "/mnt/g/CustomOS-Research/src/tools/$t" "$ST_TOOLS/bin/$t"
  chmod +x "$ST_TOOLS/bin/$t"
done
cp "/mnt/g/CustomOS-Research/src/tools/zyreca-net" "$ST_TOOLS/sbin/zyreca-net"
chmod +x "$ST_TOOLS/sbin/zyreca-net"
[ -x "$WORK/init_bin/osctl" ] && cp "$WORK/init_bin/osctl" "$ST_TOOLS/bin/osctl" && chmod +x "$ST_TOOLS/bin/osctl"
if [ -x "$WORK/init_bin/sudo" ]; then
  cp "$WORK/init_bin/sudo" "$ST_TOOLS/bin/sudo"
  chmod 4755 "$ST_TOOLS/bin/sudo"
  ln -sf /bin/sudo "$ST_TOOLS/bin/doas"
fi
cat > "$ST_TOOLS/sbin/poweroff" << 'EOF'
#!/bin/sh
if [ "${1:-}" != "-f" ] && [ -S /run/init.sock ]; then
  exec /bin/osctl poweroff
fi
exec /bin/busybox poweroff "$@"
EOF
cat > "$ST_TOOLS/sbin/reboot" << 'EOF'
#!/bin/sh
if [ "${1:-}" != "-f" ] && [ -S /run/init.sock ]; then
  exec /bin/osctl reboot
fi
exec /bin/busybox reboot "$@"
EOF
chmod +x "$ST_TOOLS/sbin/poweroff" "$ST_TOOLS/sbin/reboot"
ln -sf /sbin/poweroff "$ST_TOOLS/bin/poweroff"
ln -sf /sbin/poweroff "$ST_TOOLS/sbin/halt"
ln -sf /sbin/poweroff "$ST_TOOLS/bin/halt"
ln -sf /sbin/reboot "$ST_TOOLS/bin/reboot"
rm -f "$REPO_DIR/packages"/zyreca-tools-*.zpkg
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  zyreca-tools "0.4.4" "$ST_TOOLS" "ZyrecaOS CLI tools, multi-user, C sudo & admin poweroff/reboot" "" "$REPO_DIR"
rm -rf "$ST_TOOLS"

echo "=== 3/3 Packaging optional AMD Radeon firmware (zyreca-fw-amdgpu) ==="
FW_REPO="$WORK/linux-firmware-git"
if [ -d "$FW_REPO/.git" ]; then
  (
    cd "$FW_REPO"
    git sparse-checkout add /amdgpu/ /radeon/ 2>/dev/null || true
    git checkout
  )
  ST_AMD=$(mktemp -d)
  mkdir -p "$ST_AMD/lib/firmware"
  [ -d "$FW_REPO/amdgpu" ] && cp -a "$FW_REPO/amdgpu" "$ST_AMD/lib/firmware/"
  [ -d "$FW_REPO/radeon" ] && cp -a "$FW_REPO/radeon" "$ST_AMD/lib/firmware/"
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-fw-amdgpu "2026.12" "$ST_AMD" "AMD Radeon (amdgpu & radeon) GPU firmware blobs" "" "$REPO_DIR"
  rm -rf "$ST_AMD"
fi

echo "=== ZyrecaOS zpkg repository summary ==="
cat "$REPO_DIR/INDEX.txt"
ls -lh "$REPO_DIR/packages"
