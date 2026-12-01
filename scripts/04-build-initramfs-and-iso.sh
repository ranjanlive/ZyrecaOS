#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
OUT="${1:-/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal}"
INIT_SRC="${INIT_SRC:-/mnt/g/CustomOS-Research/src/init}"
TOOLS_DIR="${TOOLS_DIR:-/mnt/g/CustomOS-Research/src/tools}"
BUSYBOX_BIN="${BUSYBOX_BIN:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland/busybox}"
INIT_BIN="$WORK/init_bin"
ROOTFS="$WORK/initramfs_root"
SQ_ROOT="$WORK/squashfs_root"
ISO_DIR="$WORK/iso_root"
KVER="7.3.7-universal"
EDITION="${EDITION:-cli}"
REPO_DIR="${REPO_DIR:-/mnt/g/CustomOS-Research/repo/x86_64}"
if [ "$EDITION" = "desktop" ]; then
  ISO_NAME="zyreca-os-7.3.7-x86_64-desktop.iso"
else
  ISO_NAME="zyreca-os-7.3.7-x86_64-cli.iso"
fi

if [ ! -x "$BUSYBOX_BIN" ]; then
  echo "Building Zyreca OS static BusyBox first..."
  bash /mnt/g/CustomOS-Research/scripts/05-build-busybox.sh
fi

mkdir -p "$OUT" "$INIT_BIN"
rm -rf "$ROOTFS" "$SQ_ROOT" "$ISO_DIR"

echo "=== 1. Compiling custom static C PID 1 binaries & linting shell tools ==="
make -C "$INIT_SRC" OUT_DIR="$INIT_BIN"
for sh_tool in "$TOOLS_DIR/zyreca-net" "$TOOLS_DIR/zyreca-wifi" "$TOOLS_DIR/zyreca-part" "$TOOLS_DIR/zyreca-install" "$TOOLS_DIR/zyreca-power" "$TOOLS_DIR/zyreca-user" "$TOOLS_DIR/zyreca-info" "$TOOLS_DIR/zyreca-upgrade" "$TOOLS_DIR/zpkg"; do
  [ -f "$sh_tool" ] && "$BUSYBOX_BIN" sh -n "$sh_tool"
done

populate_busybox_root() {
  local dir="$1"
  local full="${2:-0}"
  mkdir -p "$dir"/{bin,sbin,etc,proc,sys,dev,run,tmp,root,usr/bin,usr/sbin,usr/share/udhcpc,mnt/iso,mnt/sq,mnt/overlay,newroot,"lib/modules/$KVER"}
  chmod 1777 "$dir/tmp"
  cp "$BUSYBOX_BIN" "$dir/bin/busybox"
  chmod +x "$dir/bin/busybox"

  if [ "$full" = "1" ]; then
    for cmd in $("$BUSYBOX_BIN" --list); do
      [ "$cmd" = "init" ] || [ "$cmd" = "linuxrc" ] || ln -sf /bin/busybox "$dir/bin/$cmd"
    done
  else
    for cmd in sh ash ls cat echo mount umount mkdir rmdir cp mv rm ln chmod chown \
               ps top free df dmesg uname hostname ip ping udhcpc modprobe insmod \
               rmmod lsmod blkid poweroff reboot halt sleep clear grep sed awk \
               head tail wc find vi setsid cttyhack switch_root kill less xargs; do
      ln -sf /bin/busybox "$dir/bin/$cmd"
    done
  fi
  ln -sf /bin/busybox "$dir/sbin/modprobe"
  ln -sf /bin/busybox "$dir/sbin/insmod"
  ln -sf /bin/busybox "$dir/sbin/poweroff"
  ln -sf /bin/busybox "$dir/sbin/reboot"
}

echo "=== 2. Building ZyrecaOS Stage-2 RootFS (all 6,082 modules + BusyBox 1.38.0 + Wi-Fi/TLS/SSH + Firmware + C PID 1) ==="
populate_busybox_root "$SQ_ROOT" 1
chmod 4755 "$SQ_ROOT/bin/busybox"
ln -sf /bin/busybox "$SQ_ROOT/sbin/getty"
mkdir -p "$SQ_ROOT"/{home,etc/skel,etc/ssl/certs,etc/dropbear,etc/modprobe.d,etc/zyreca,etc/zpkg,var/log,var/lib/zpkg/installed,var/cache/zpkg,lib/firmware,usr/local/bin,usr/local/sbin,usr/share/zyreca-boot,usr/share/terminfo}
chmod 755 "$SQ_ROOT/home"
cp "$INIT_BIN/init" "$SQ_ROOT/sbin/init"
cp "$INIT_BIN/osctl" "$SQ_ROOT/bin/osctl"
cp "$INIT_BIN/zyreca-bios-boot" "$SQ_ROOT/sbin/zyreca-bios-boot"
cp "$INIT_BIN/sudo" "$SQ_ROOT/bin/sudo"
chmod +x "$SQ_ROOT/sbin/init" "$SQ_ROOT/bin/osctl" "$SQ_ROOT/sbin/zyreca-bios-boot"
chmod 4755 "$SQ_ROOT/bin/sudo"
ln -sf /bin/sudo "$SQ_ROOT/bin/doas"

USERLAND_DIR="${USERLAND_DIR:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-userland}"
TOOLS_DIR="${TOOLS_DIR:-/mnt/g/CustomOS-Research/src/tools}"
FW_DIR="${FW_DIR:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-firmware/lib/firmware}"

if [ -d "$USERLAND_DIR/dynlibs" ] && [ -f "$USERLAND_DIR/dynlibs/libc.so" ]; then
  mkdir -p "$SQ_ROOT/lib" "$SQ_ROOT/usr/lib"
  cp -L "$USERLAND_DIR/dynlibs/libc.so" "$SQ_ROOT/usr/lib/libc.so"
  chmod 755 "$SQ_ROOT/usr/lib/libc.so"
  ln -sf /usr/lib/libc.so "$SQ_ROOT/lib/ld-musl-x86_64.so.1"
  ln -sf /lib/ld-musl-x86_64.so.1 "$SQ_ROOT/bin/ldd"
  cat > "$SQ_ROOT/etc/ld-musl-x86_64.path" << 'EOF'
/lib
/usr/lib
EOF
  if [ -f "$USERLAND_DIR/dynlibs/libgcc_s.so.1" ]; then
    cp -L "$USERLAND_DIR/dynlibs/libgcc_s.so.1" "$SQ_ROOT/usr/lib/libgcc_s.so.1"
    ln -sf libgcc_s.so.1 "$SQ_ROOT/usr/lib/libgcc_s.so"
  fi
  if [ -f "$USERLAND_DIR/dynlibs/libstdc++.so.6.0.33" ]; then
    cp -L "$USERLAND_DIR/dynlibs/libstdc++.so.6.0.33" "$SQ_ROOT/usr/lib/libstdc++.so.6.0.33"
    ln -sf libstdc++.so.6.0.33 "$SQ_ROOT/usr/lib/libstdc++.so.6"
    ln -sf libstdc++.so.6.0.33 "$SQ_ROOT/usr/lib/libstdc++.so"
  fi
  if [ -f "$USERLAND_DIR/dynlibs/libz.so.1.4" ]; then
    cp -L "$USERLAND_DIR/dynlibs/libz.so.1.4" "$SQ_ROOT/usr/lib/libz.so.1.4"
    ln -sf libz.so.1.4 "$SQ_ROOT/usr/lib/libz.so.1"
    ln -sf libz.so.1.4 "$SQ_ROOT/usr/lib/libz.so"
  fi
  for olib in libcrypto.so.3 libssl.so.3; do
    if [ -f "$USERLAND_DIR/dynlibs/$olib" ]; then
      cp -L "$USERLAND_DIR/dynlibs/$olib" "$SQ_ROOT/usr/lib/$olib"
      chmod 755 "$SQ_ROOT/usr/lib/$olib"
    fi
  done
  ln -sf libcrypto.so.3 "$SQ_ROOT/usr/lib/libcrypto.so"
  ln -sf libssl.so.3 "$SQ_ROOT/usr/lib/libssl.so"
fi

for b in wpa_supplicant iw; do
  [ -x "$USERLAND_DIR/$b" ] && cp "$USERLAND_DIR/$b" "$SQ_ROOT/usr/sbin/$b" && chmod +x "$SQ_ROOT/usr/sbin/$b"
done
for b in wpa_cli wpa_passphrase curl dropbearmulti nano openssl; do
  [ -x "$USERLAND_DIR/$b" ] && cp "$USERLAND_DIR/$b" "$SQ_ROOT/usr/bin/$b" && chmod +x "$SQ_ROOT/usr/bin/$b"
done
if [ -d "$WORK/musl_sysroot/share/terminfo" ]; then
  for ti in l/linux v/vt100 x/xterm x/xterm-256color; do
    if [ -f "$WORK/musl_sysroot/share/terminfo/$ti" ]; then
      mkdir -p "$SQ_ROOT/usr/share/terminfo/$(dirname "$ti")"
      cp "$WORK/musl_sysroot/share/terminfo/$ti" "$SQ_ROOT/usr/share/terminfo/$ti"
    fi
  done
fi
for b in mkfs.fat fsck.fat mke2fs e2fsck tune2fs resize2fs fdisk sfdisk partx wipefs blkid lsblk; do
  if [ -x "$USERLAND_DIR/$b" ]; then
    rm -f "$SQ_ROOT/bin/$b" "$SQ_ROOT/sbin/$b"
    cp "$USERLAND_DIR/$b" "$SQ_ROOT/sbin/$b"
    chmod +x "$SQ_ROOT/sbin/$b"
  fi
done
if [ -x "$SQ_ROOT/sbin/mke2fs" ]; then
  rm -f "$SQ_ROOT/bin/mkfs.ext2" "$SQ_ROOT/bin/mkfs.ext3" "$SQ_ROOT/bin/mkfs.ext4" "$SQ_ROOT/bin/mkfs.vfat"
  ln -sf /sbin/mke2fs "$SQ_ROOT/sbin/mkfs.ext4"
  ln -sf /sbin/mke2fs "$SQ_ROOT/sbin/mkfs.ext3"
  ln -sf /sbin/mke2fs "$SQ_ROOT/sbin/mkfs.ext2"
  ln -sf /sbin/e2fsck "$SQ_ROOT/sbin/fsck.ext4"
  ln -sf /sbin/mkfs.fat "$SQ_ROOT/sbin/mkfs.vfat"
fi
if [ -x "$SQ_ROOT/usr/bin/dropbearmulti" ]; then
  ln -sf /usr/bin/dropbearmulti "$SQ_ROOT/usr/bin/dbclient"
  ln -sf /usr/bin/dropbearmulti "$SQ_ROOT/usr/bin/ssh"
  ln -sf /usr/bin/dropbearmulti "$SQ_ROOT/usr/bin/scp"
  ln -sf /usr/bin/dropbearmulti "$SQ_ROOT/usr/bin/dropbearkey"
  ln -sf /usr/bin/dropbearmulti "$SQ_ROOT/usr/sbin/dropbear"
fi
[ -f "$TOOLS_DIR/zyreca-net" ] && cp "$TOOLS_DIR/zyreca-net" "$SQ_ROOT/sbin/zyreca-net" && chmod +x "$SQ_ROOT/sbin/zyreca-net"
[ -f "$TOOLS_DIR/zyreca-wifi" ] && cp "$TOOLS_DIR/zyreca-wifi" "$SQ_ROOT/bin/zyreca-wifi" && chmod +x "$SQ_ROOT/bin/zyreca-wifi"
[ -f "$TOOLS_DIR/zyreca-part" ] && cp "$TOOLS_DIR/zyreca-part" "$SQ_ROOT/bin/zyreca-part" && chmod +x "$SQ_ROOT/bin/zyreca-part"
[ -f "$TOOLS_DIR/zyreca-install" ] && cp "$TOOLS_DIR/zyreca-install" "$SQ_ROOT/bin/zyreca-install" && chmod +x "$SQ_ROOT/bin/zyreca-install"
[ -f "$TOOLS_DIR/zyreca-power" ] && cp "$TOOLS_DIR/zyreca-power" "$SQ_ROOT/bin/zyreca-power" && chmod +x "$SQ_ROOT/bin/zyreca-power"
[ -f "$TOOLS_DIR/zyreca-user" ] && cp "$TOOLS_DIR/zyreca-user" "$SQ_ROOT/bin/zyreca-user" && chmod +x "$SQ_ROOT/bin/zyreca-user"
[ -f "$TOOLS_DIR/zyreca-info" ] && cp "$TOOLS_DIR/zyreca-info" "$SQ_ROOT/bin/zyreca-info" && chmod +x "$SQ_ROOT/bin/zyreca-info"
[ -f "$TOOLS_DIR/zyreca-upgrade" ] && cp "$TOOLS_DIR/zyreca-upgrade" "$SQ_ROOT/bin/zyreca-upgrade" && chmod +x "$SQ_ROOT/bin/zyreca-upgrade"
[ -f "$TOOLS_DIR/zpkg" ] && cp "$TOOLS_DIR/zpkg" "$SQ_ROOT/bin/zpkg" && chmod +x "$SQ_ROOT/bin/zpkg"

# Clean poweroff/reboot/halt wrappers routing through PID 1 (works for root + wheel admins)
rm -f "$SQ_ROOT/bin/poweroff" "$SQ_ROOT/sbin/poweroff" "$SQ_ROOT/bin/reboot" "$SQ_ROOT/sbin/reboot" "$SQ_ROOT/bin/halt" "$SQ_ROOT/sbin/halt"
cat > "$SQ_ROOT/sbin/poweroff" << 'EOF'
#!/bin/sh
if [ "${1:-}" != "-f" ] && [ -S /run/init.sock ]; then
  exec /bin/osctl poweroff
fi
exec /bin/busybox poweroff "$@"
EOF
cat > "$SQ_ROOT/sbin/reboot" << 'EOF'
#!/bin/sh
if [ "${1:-}" != "-f" ] && [ -S /run/init.sock ]; then
  exec /bin/osctl reboot
fi
exec /bin/busybox reboot "$@"
EOF
chmod +x "$SQ_ROOT/sbin/poweroff" "$SQ_ROOT/sbin/reboot"
ln -sf /sbin/poweroff "$SQ_ROOT/bin/poweroff"
ln -sf /sbin/poweroff "$SQ_ROOT/sbin/halt"
ln -sf /sbin/poweroff "$SQ_ROOT/bin/halt"
ln -sf /sbin/reboot "$SQ_ROOT/bin/reboot"

cat > "$SQ_ROOT/etc/zpkg/repo.conf" << 'EOF'
# ZyrecaOS Package Repository Configuration (os.zyreca.com)
REPO_URL=https://os.zyreca.com/repo/x86_64
VERIFY_SIG=1
PUBKEY_FILE=/etc/zpkg/zyreca-repo.pub
EOF
if [ -f /mnt/g/CustomOS-Research/src/zpkg/zyreca-repo.pub ]; then
  cp /mnt/g/CustomOS-Research/src/zpkg/zyreca-repo.pub "$SQ_ROOT/etc/zpkg/zyreca-repo.pub"
  chmod 644 "$SQ_ROOT/etc/zpkg/zyreca-repo.pub"
fi

if [ "$EDITION" = "desktop" ]; then
  cat << 'EOF' > "$SQ_ROOT/etc/zyreca/services.conf"
# ZyrecaOS Desktop Service Configuration (os.zyreca.com)
# Format: name|enabled(0/1)|respawn(0/1)|tty(- or /dev/ttyX)|command
tty1-sh|1|1|/dev/tty1|/bin/sh -l
seatd|1|1|-|/usr/bin/seatd -g video -u root
sshd|0|1|-|/usr/sbin/dropbear -F -E -R
EOF
else
  cat << 'EOF' > "$SQ_ROOT/etc/zyreca/services.conf"
# ZyrecaOS Service Configuration (os.zyreca.com)
# Format: name|enabled(0/1)|respawn(0/1)|tty(- or /dev/ttyX)|command
tty1-sh|1|1|/dev/tty1|/bin/sh
sshd|0|1|-|/usr/sbin/dropbear -F -E -R
EOF
fi

echo "Generating standalone UEFI & Legacy BIOS GRUB payloads for zyreca-install..."
cat << 'EOF' > "$WORK/early_disk.cfg"
search --no-floppy --file --set=root /boot/zyrecaos.tag
set prefix=($root)/boot/grub
configfile $prefix/grub.cfg
EOF
grub-mkimage -O x86_64-efi -c "$WORK/early_disk.cfg" -p /boot/grub \
  -o "$SQ_ROOT/usr/share/zyreca-boot/BOOTX64.EFI" \
  part_gpt part_msdos fat ext2 search search_fs_file search_fs_uuid \
  linux normal all_video efi_gop efi_uga configfile echo test reboot halt ls loadenv gzio
grub-mkimage -O i386-pc -c "$WORK/early_disk.cfg" -p /boot/grub \
  -o "$SQ_ROOT/usr/share/zyreca-boot/core.img" \
  biosdisk part_gpt part_msdos fat ext2 search search_fs_file search_fs_uuid \
  linux normal all_video configfile echo test reboot halt ls loadenv gzio
cp /usr/lib/grub/i386-pc/boot.img "$SQ_ROOT/usr/share/zyreca-boot/boot.img"

echo "zyreca" > "$SQ_ROOT/etc/hostname"
if [ "$EDITION" = "desktop" ]; then
  cat << 'EOF' > "$SQ_ROOT/etc/os-release"
NAME="ZyrecaOS"
VERSION="0.5 Desktop (Linux 7.3.7-universal)"
VERSION_ID="0.5"
ID=zyreca
HOME_URL="https://os.zyreca.com"
PRETTY_NAME="ZyrecaOS 0.5 Desktop (os.zyreca.com) - Linux 7.3.7-universal"
EOF
else
  cat << 'EOF' > "$SQ_ROOT/etc/os-release"
NAME="ZyrecaOS"
VERSION="0.5 (Linux 7.3.7-universal)"
VERSION_ID="0.5"
ID=zyreca
HOME_URL="https://os.zyreca.com"
PRETTY_NAME="ZyrecaOS 0.5 (os.zyreca.com) - Linux 7.3.7-universal"
EOF
fi
cat << 'EOF' > "$SQ_ROOT/etc/passwd"
root:x:0:0:root:/root:/bin/sh
nobody:x:65534:65534:nobody:/:/bin/false
EOF
cat << 'EOF' > "$SQ_ROOT/etc/shadow"
root::0:0:99999:7:::
nobody:!:0:0:99999:7:::
EOF
chmod 600 "$SQ_ROOT/etc/shadow"
cat << 'EOF' > "$SQ_ROOT/etc/group"
root:x:0:
tty:x:5:
disk:x:6:
wheel:x:10:
audio:x:11:
video:x:12:
input:x:13:
users:x:100:
nobody:x:65534:
EOF
cat << 'EOF' > "$SQ_ROOT/etc/sudoers"
# ZyrecaOS sudoers (os.zyreca.com)
# Note: users with a blank password or NOPASSWD do not prompt for a password.
%wheel ALL=(ALL) ALL
EOF
chmod 440 "$SQ_ROOT/etc/sudoers"
cat << 'EOF' > "$SQ_ROOT/etc/busybox.conf"
[SUID]
su = ssx root.root
passwd = ssx root.root
vlock = ssx root.root
ping = ssx root.root
ping6 = ssx root.root
traceroute = ssx root.root
EOF
chmod 600 "$SQ_ROOT/etc/busybox.conf"
cat << 'EOF' > "$SQ_ROOT/etc/hosts"
127.0.0.1 localhost zyreca
::1       localhost zyreca
EOF
cat << 'EOF' > "$SQ_ROOT/etc/nsswitch.conf"
hosts: files dns
EOF
cat << 'EOF' > "$SQ_ROOT/etc/resolv.conf"
nameserver 1.1.1.1
nameserver 8.8.8.8
EOF
cat << 'EOF' > "$SQ_ROOT/etc/zyreca/shinit.sh"
# Interactive BusyBox ash defaults (sourced on login and via $ENV)
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export TERM="${TERM:-linux}"
export EDITOR="${EDITOR:-nano}"
export PAGER="${PAGER:-less}"

if [ -n "${HOME:-}" ] && [ -w "$HOME" ]; then
  export HISTFILE="$HOME/.ash_history"
  export HISTSIZE=500
  export HISTFILESIZE=2000
fi

_uid=$(id -u 2>/dev/null || echo 1000)
_u=$(id -un 2>/dev/null || echo user)
_h=$(hostname 2>/dev/null || echo zyreca)
if [ "${TERM:-dumb}" != "dumb" ]; then
  _e=$(printf '\033')
  if [ "$_uid" = "0" ]; then
    export PS1="\[${_e}[1;31m\]${_u}@${_h}\[${_e}[0m\]:\[${_e}[1;36m\]\w\[${_e}[0m\]# "
  else
    export PS1="\[${_e}[1;32m\]${_u}@${_h}\[${_e}[0m\]:\[${_e}[1;36m\]\w\[${_e}[0m\]\$ "
  fi
  unset _e
else
  export PS1="${_u}@${_h}:\w\$ "
fi
unset _uid _u _h

alias ls='ls --color=auto'
alias ll='ls -la --color=auto'
alias la='ls -A --color=auto'
alias grep='grep --color=auto'
alias cls='clear'
alias rst='reset'
EOF

cat << 'EOF' > "$SQ_ROOT/etc/profile"
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export TERM="${TERM:-linux}"
export EDITOR="${EDITOR:-nano}"
export PAGER="${PAGER:-less}"
export ENV=/etc/zyreca/shinit.sh
case "$-" in
  *i*)
    [ -r /etc/zyreca/shinit.sh ] && . /etc/zyreca/shinit.sh
    if [ -x /usr/bin/zyreca-wm ] && [ -z "${WAYLAND_DISPLAY:-}" ] && [ "$(tty 2>/dev/null || true)" = "/dev/tty1" ] && [ ! -f /tmp/.zyreca_gui_started ]; then
      touch /tmp/.zyreca_gui_started
      _w=0
      while [ ! -S /run/seatd.sock ] && [ "$_w" -lt 40 ]; do
        sleep 0.1
        _w=$((_w + 1))
      done
      unset _w
      zyreca-session || echo "Desktop exited. Run 'startgui' to launch again."
    fi
    ;;
esac
EOF

cat << 'EOF' > "$SQ_ROOT/etc/skel/.profile"
[ -r /etc/profile ] && . /etc/profile
[ -n "${HOME:-}" ] && [ -w "$HOME" ] && touch "$HOME/.ash_history" 2>/dev/null || true
EOF
cp "$SQ_ROOT/etc/skel/.profile" "$SQ_ROOT/root/.profile"
chmod 644 "$SQ_ROOT/etc/zyreca/shinit.sh" "$SQ_ROOT/etc/profile" "$SQ_ROOT/etc/skel/.profile" "$SQ_ROOT/root/.profile"
cat << 'EOF' > "$SQ_ROOT/etc/modprobe.d/blacklist.conf"
# Skip locked BIOS SPI flash and duplicate pcspkr probes on consumer laptops
blacklist spi_nor
blacklist intel_spi_pci
blacklist spi_intel_pci
blacklist pcspkr
EOF
[ -f /etc/protocols ] && cp /etc/protocols "$SQ_ROOT/etc/protocols"
[ -f /etc/services ] && cp /etc/services "$SQ_ROOT/etc/services"
[ -f /etc/ssl/certs/ca-certificates.crt ] && cp /etc/ssl/certs/ca-certificates.crt "$SQ_ROOT/etc/ssl/certs/ca-certificates.crt" && ln -sf /etc/ssl/certs/ca-certificates.crt "$SQ_ROOT/etc/ssl/cert.pem"

cat << 'EOF' > "$SQ_ROOT/usr/share/udhcpc/default.script"
#!/bin/sh
[ "$1" = "bound" ] || [ "$1" = "renew" ] || exit 0
ip addr flush dev "$interface" 2>/dev/null || true
ip addr add "$ip/${subnet:-24}" dev "$interface"
[ -n "$router" ] && ip route replace default via "$router" dev "$interface" 2>/dev/null || true
: > /etc/resolv.conf
for d in $dns; do
  echo "nameserver $d" >> /etc/resolv.conf
done
if [ ! -f /run/ntpd.synced ]; then
  touch /run/ntpd.synced
  ntpd -nq -p pool.ntp.org >/dev/null 2>&1 &
fi
EOF
chmod +x "$SQ_ROOT/usr/share/udhcpc/default.script"

if [ "${INCLUDE_FIRMWARE:-1}" = "1" ] && [ -d "$FW_DIR" ]; then
  echo "Copying laptop Wi-Fi, NIC, GPU, and regulatory firmware into SquashFS..."
  cp -a "$FW_DIR"/. "$SQ_ROOT/lib/firmware/"
  python3 - "$SQ_ROOT/lib/firmware" << 'PY'
import os, pathlib, sys
fw = pathlib.Path(sys.argv[1])
whence = fw / "WHENCE"
created = 0
if whence.exists():
    for line in whence.read_text(errors="ignore").splitlines():
        if not line.startswith("Link:"):
            continue
        rest = line[5:].strip()
        if " -> " not in rest:
            continue
        src_rel, dst_rel = [x.strip() for x in rest.split(" -> ", 1)]
        if os.path.isabs(dst_rel):
            continue
        link_path = fw / src_rel
        # Target relative to link's directory (Linux kernel firmware standard)
        target_abs = fw / dst_rel if not dst_rel.startswith("..") else (link_path.parent / dst_rel).resolve()
        if not target_abs.exists():
            # Also try relative from link parent
            alt = (link_path.parent / dst_rel)
            if alt.exists():
                target_abs = alt
            else:
                continue
        link_path.parent.mkdir(parents=True, exist_ok=True)
        if not link_path.exists() and not link_path.is_symlink():
            rel_target = os.path.relpath(target_abs, start=link_path.parent)
            os.symlink(rel_target, link_path)
            created += 1
    whence.unlink()
print(f"Created {created} WHENCE firmware symlinks cleanly.")
PY
fi

MODSRC="$WORK/rootfs_mods/lib/modules/$KVER"
echo "Copying full universal module tree into Stage-2 SquashFS..."
cp -a "$MODSRC"/. "$SQ_ROOT/lib/modules/$KVER/"
rm -f "$SQ_ROOT/lib/modules/$KVER/build" "$SQ_ROOT/lib/modules/$KVER/source"
depmod -b "$SQ_ROOT" "$KVER" 2>/dev/null || true

if [ "$EDITION" = "desktop" ]; then
  echo "=== 2b. Installing ZyrecaOS Desktop GUI stack (Wayland + Mesa + wlroots + PipeWire + zyreca-wm + foot) ==="
  mkdir -p "$SQ_ROOT/run/user"
  for pkg in musl-libc wayland-base zyreca-input-seat gui-drm mesa-dri zyreca-fonts-cairo alsa-utils pipewire wlroots foot htop zyreca-desktop; do
    zpkg_file=$(ls "$REPO_DIR/packages/${pkg}-"*-x86_64.zpkg 2>/dev/null | head -n 1 || true)
    [ -f "$zpkg_file" ] || { echo "ERROR: Missing desktop package '${pkg}' in $REPO_DIR/packages!"; exit 1; }
    echo "  + Embedding $(basename "$zpkg_file") into Desktop rootfs..."
    unxz -dc "$zpkg_file" | tar -tf - | sed 's|^\./||' | grep -vE '^(PKGINFO)?$' | grep -v '/$' > "$SQ_ROOT/var/lib/zpkg/installed/${pkg}.files" || true
    unxz -dc "$zpkg_file" | tar -xf - -C "$SQ_ROOT"
    if [ -f "$SQ_ROOT/PKGINFO" ]; then
      grep -v '^arch=' "$SQ_ROOT/PKGINFO" > "$SQ_ROOT/var/lib/zpkg/installed/${pkg}.info"
      rm -f "$SQ_ROOT/PKGINFO"
    fi
  done
  if [ -f "$SQ_ROOT/etc/fonts/fonts.conf" ] && ! grep -q '/usr/share/fonts/TTF' "$SQ_ROOT/etc/fonts/fonts.conf"; then
    mkdir -p "$SQ_ROOT/etc/fonts/conf.d"
    cat > "$SQ_ROOT/etc/fonts/conf.d/09-zyreca-fonts.conf" << 'EOF'
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/usr/share/fonts</dir>
  <dir>/usr/share/fonts/TTF</dir>
</fontconfig>
EOF
  fi
fi

mkdir -p "$ISO_DIR/boot/grub" "$ISO_DIR/live"
mksquashfs "$SQ_ROOT" "$ISO_DIR/live/filesystem.squashfs" -all-root -comp zstd -Xcompression-level 9 -noappend -quiet

echo "=== 3. Building Stage-1 initramfs (stage1_init + dependency-resolved early modules) ==="
populate_busybox_root "$ROOTFS" 0
cp "$INIT_BIN/stage1_init" "$ROOTFS/init"
cp "$INIT_BIN/init" "$ROOTFS/sbin/init"
cp "$INIT_BIN/osctl" "$ROOTFS/bin/osctl"
chmod +x "$ROOTFS/init" "$ROOTFS/sbin/init" "$ROOTFS/bin/osctl"
echo "zyreca" > "$ROOTFS/etc/hostname"

MODDST="$ROOTFS/lib/modules/$KVER"
cp "$MODSRC"/modules.* "$MODDST/" 2>/dev/null || true

python3 - "$MODSRC" "$MODDST" << 'PY'
import pathlib, shutil, sys

modsrc = pathlib.Path(sys.argv[1])
moddst = pathlib.Path(sys.argv[2])
dep_file = modsrc / "modules.dep"

deps = {}
if dep_file.exists():
    for line in dep_file.read_text().splitlines():
        if ":" not in line:
            continue
        k, v = line.split(":", 1)
        deps[k.strip()] = [x.strip() for x in v.split() if x.strip()]

seeds = [
    "overlay.ko", "isofs.ko", "udf.ko",
    "nvme.ko", "ahci.ko", "usb-storage.ko", "uas.ko",
    "mmc_block.ko", "sdhci-pci.ko", "sdhci-acpi.ko",
    "usbhid.ko", "hid-generic.ko", "i2c-hid.ko", "i2c-hid-acpi.ko",
    "e1000.ko", "r8169.ko", "virtio_blk.ko", "virtio_scsi.ko"
]

to_copy = set()
queue = []
for rel in deps:
    name = pathlib.Path(rel).name
    if name in seeds:
        queue.append(rel)

while queue:
    cur = queue.pop()
    if cur in to_copy:
        continue
    to_copy.add(cur)
    for d in deps.get(cur, []):
        if d not in to_copy:
            queue.append(d)

for rel in sorted(to_copy):
    src = modsrc / rel
    dst = moddst / rel
    if src.exists():
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

print(f"Copied {len(to_copy)} dependency-resolved early-boot .ko modules into initramfs.")
PY

depmod -b "$ROOTFS" "$KVER" 2>/dev/null || true

(cd "$ROOTFS" && find . -print0 | cpio --null -ov --format=newc 2>/dev/null | gzip -9 > "$WORK/initramfs.cpio.gz")

echo "=== 4. Building Hybrid BIOS + UEFI Live ISO ==="
cp "$WORK/build/arch/x86/boot/bzImage" "$ISO_DIR/boot/vmlinuz-$KVER"
cp "$WORK/initramfs.cpio.gz" "$ISO_DIR/boot/initramfs.cpio.gz"

cat << 'EOF' > "$ISO_DIR/boot/grub/grub.cfg"
insmod all_video
set gfxpayload=keep
set timeout=3
set default=0

menuentry "ZyrecaOS (os.zyreca.com) - Linux 7.3.7-universal" {
    linux /boot/vmlinuz-7.3.7-universal quiet loglevel=3 console=tty0
    initrd /boot/initramfs.cpio.gz
}

menuentry "ZyrecaOS (Serial Console ttyS0 + Screen)" {
    linux /boot/vmlinuz-7.3.7-universal quiet loglevel=3 console=tty0 console=ttyS0
    initrd /boot/initramfs.cpio.gz
}

menuentry "ZyrecaOS (Verbose / Debug)" {
    linux /boot/vmlinuz-7.3.7-universal console=tty0 verbose
    initrd /boot/initramfs.cpio.gz
}
EOF

grub-mkrescue -o "$OUT/$ISO_NAME" "$ISO_DIR"
[ "$EDITION" = "cli" ] && cp -f "$OUT/$ISO_NAME" "$OUT/zyreca-os-7.3.7-x86_64-live.iso"
cp "$WORK/build/arch/x86/boot/bzImage" "$OUT/vmlinuz-$KVER"
cp "$WORK/initramfs.cpio.gz" "$OUT/initramfs-$KVER.cpio.gz"
cp "$WORK/build/.config" "$OUT/config-$KVER"
tar -C "$WORK/rootfs_mods" -cf - "lib/modules/$KVER" | zstd -f -T0 -9 -o "$OUT/modules-$KVER.tar.zst"

echo "=== 5. Boot smoke test in QEMU (-kernel/-initrd C PID 1) ==="
timeout 30s qemu-system-x86_64 \
  -kernel "$OUT/vmlinuz-$KVER" \
  -initrd "$OUT/initramfs-$KVER.cpio.gz" \
  -m 512M \
  -smp 2 \
  -nographic \
  -no-reboot \
  -append "console=ttyS0 quiet autotest=1" < /dev/null
