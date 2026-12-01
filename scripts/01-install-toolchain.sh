#!/usr/bin/env bash
set -euo pipefail

echo "=== Installing Linux kernel & OS build toolchain (Ubuntu 24.04) ==="
sudo apt-get update
sudo apt-get install -y \
  build-essential \
  bc \
  flex \
  bison \
  dwarves \
  libelf-dev \
  libssl-dev \
  libncurses-dev \
  xz-utils \
  zstd \
  cpio \
  xorriso \
  grub-pc-bin \
  grub-efi-amd64-bin \
  ovmf \
  squashfs-tools \
  dosfstools \
  mtools \
  musl-tools \
  busybox-static \
  qemu-system-x86

echo "=== Toolchain installation complete ==="
