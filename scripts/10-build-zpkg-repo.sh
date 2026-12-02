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

echo "=== 2/5 Packaging zyreca-tools (OTA CLI & upgrader) ==="
ST_TOOLS=$(mktemp -d)
mkdir -p "$ST_TOOLS/bin" "$ST_TOOLS/sbin"
for t in zpkg zyreca-wifi zyreca-part zyreca-install zyreca-power zyreca-user zyreca-info zyreca-upgrade; do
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
  zyreca-tools "0.5.1" "$ST_TOOLS" "ZyrecaOS CLI tools, zyreca-info, zyreca-upgrade, URL-capable signed zpkg & C sudo" "" "$REPO_DIR"
rm -rf "$ST_TOOLS"

echo "=== 3/5 Packaging zyreca-base (core PID 1, BusyBox, OpenSSL, libs & stateless configs) ==="
if [ -d "$WORK/squashfs_root/bin" ] && [ -x "$WORK/squashfs_root/sbin/init" ]; then
  ST_BASE=$(mktemp -d)
  SQ="$WORK/squashfs_root"
  mkdir -p "$ST_BASE/bin" "$ST_BASE/sbin" "$ST_BASE/lib" "$ST_BASE/usr/bin" "$ST_BASE/usr/sbin" "$ST_BASE/usr/lib" \
           "$ST_BASE/usr/local/bin" "$ST_BASE/usr/local/sbin" "$ST_BASE/usr/share/zyreca-boot" \
           "$ST_BASE/etc/zpkg" "$ST_BASE/etc/zyreca" "$ST_BASE/etc/skel" "$ST_BASE/etc/ssl/certs"
  cp -a "$SQ/bin/busybox" "$SQ/bin/ldd" "$ST_BASE/bin/" 2>/dev/null || true
  cp -a "$SQ/sbin/init" "$SQ/sbin/zyreca-bios-boot" "$ST_BASE/sbin/" 2>/dev/null || true
  cp -a "$SQ/lib/ld-musl-x86_64.so.1" "$ST_BASE/lib/" 2>/dev/null || true
  for libf in libc.so libcrypto.so libcrypto.so.3 libssl.so libssl.so.3 libz.so libz.so.1 libz.so.1.4 libgcc_s.so libgcc_s.so.1 libstdc++.so libstdc++.so.6 libstdc++.so.6.0.33; do
    [ -e "$SQ/usr/lib/$libf" ] && cp -a "$SQ/usr/lib/$libf" "$ST_BASE/usr/lib/"
  done
  for ubin in openssl curl nano wpa_cli wpa_passphrase dropbearmulti dbclient ssh scp dropbearkey; do
    [ -e "$SQ/usr/bin/$ubin" ] && cp -a "$SQ/usr/bin/$ubin" "$ST_BASE/usr/bin/"
  done
  for usbin in wpa_supplicant iw dropbear; do
    [ -e "$SQ/usr/sbin/$usbin" ] && cp -a "$SQ/usr/sbin/$usbin" "$ST_BASE/usr/sbin/"
  done
  cp -a "$SQ/usr/share/zyreca-boot/." "$ST_BASE/usr/share/zyreca-boot/" 2>/dev/null || true
  # Stateless configs ONLY (never include passwd, shadow, group, hostname, hosts, fstab, wpa_supplicant.conf, services.conf!)
  for cfg in etc/os-release etc/profile etc/skel/.profile etc/busybox.conf etc/nsswitch.conf \
             etc/ld-musl-x86_64.path etc/zpkg/repo.conf etc/zpkg/zyreca-repo.pub etc/zyreca/shinit.sh \
             etc/ssl/certs/ca-certificates.crt etc/ssl/cert.pem; do
    [ -e "$SQ/$cfg" ] && cp -a "$SQ/$cfg" "$ST_BASE/$cfg"
  done
  chmod 4755 "$ST_BASE/bin/busybox"
  rm -f "$REPO_DIR/packages"/zyreca-base-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-base "0.5.0" "$ST_BASE" "ZyrecaOS base PID 1, BusyBox, OpenSSL 3.6.5, musl libs & shell defaults" "zyreca-tools" "$REPO_DIR"
  rm -rf "$ST_BASE"
fi

echo "=== 4/5 Packaging zyreca-kernel (Linux 7.3.7-universal bzImage + Stage-1 initramfs) ==="
KERNEL_OUT="/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal"
if [ -f "$KERNEL_OUT/vmlinuz-7.3.7-universal" ] && [ -f "$KERNEL_OUT/initramfs-7.3.7-universal.cpio.gz" ]; then
  ST_KERN=$(mktemp -d)
  mkdir -p "$ST_KERN/boot"
  cp "$KERNEL_OUT/vmlinuz-7.3.7-universal" "$ST_KERN/boot/vmlinuz-7.3.7-universal"
  cp "$KERNEL_OUT/initramfs-7.3.7-universal.cpio.gz" "$ST_KERN/boot/initramfs.cpio.gz"
  echo "7.3.7-universal" > "$ST_KERN/boot/zyreca-kernel.version"
  rm -f "$REPO_DIR/packages"/zyreca-kernel-*.zpkg
  bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-kernel "7.3.7" "$ST_KERN" "ZyrecaOS Linux 7.3.7 universal kernel + Stage-1 initramfs" "" "$REPO_DIR"
  rm -rf "$ST_KERN"
fi

echo "=== 5/5 Packaging optional AMD Radeon firmware (zyreca-fw-amdgpu) ==="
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
  XZ_OPT="-9e -T1" bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
    zyreca-fw-amdgpu "2026.12" "$ST_AMD" "AMD Radeon (amdgpu & radeon) GPU firmware blobs" "" "$REPO_DIR"
  rm -rf "$ST_AMD"
fi

echo "=== ZyrecaOS zpkg repository summary ==="
cat "$REPO_DIR/INDEX.txt"
ls -lh "$REPO_DIR/packages"
