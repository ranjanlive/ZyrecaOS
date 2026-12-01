#!/usr/bin/env bash
set -euo pipefail

WORK="${WORK:-$HOME/linux-os}"
FW_REPO="$WORK/linux-firmware-git"
OUT_FW="${1:-/mnt/g/CustomOS-Research/artifacts/x86_64/zyreca-firmware/lib/firmware}"

mkdir -p "$WORK" "$OUT_FW"

if [ ! -d "$FW_REPO/.git" ]; then
  echo "=== Cloning sparse upstream linux-firmware from kernel-firmware GitLab ==="
  git clone --depth 1 --filter=blob:none --no-checkout \
    https://gitlab.com/kernel-firmware/linux-firmware.git \
    "$FW_REPO"
fi

cd "$FW_REPO"
git sparse-checkout set --no-cone \
  '/iwlwifi-*' \
  '/ath9k_htc/' \
  '/ath10k/' \
  '/ath11k/' \
  '/rtlwifi/' \
  '/rtw88/' \
  '/rtw89/' \
  '/brcm/' \
  '/mediatek/mt76*' \
  '/mediatek/mt79*' \
  '/rtl_nic/' \
  '/e100/' \
  '/intel/ibt-*' \
  '/intel/iwlwifi/' \
  '/i915/' \
  '/WHENCE' \
  '/LICENCE.*' \
  '/LICENSE.*'
git checkout

echo "=== Copying selected firmware blobs to $OUT_FW ==="
for item in ath9k_htc ath10k ath11k rtlwifi rtw88 rtw89 brcm rtl_nic e100 i915 WHENCE; do
  if [ -e "$FW_REPO/$item" ]; then
    cp -a "$FW_REPO/$item" "$OUT_FW/"
  fi
done
if [ -d "$FW_REPO/mediatek" ]; then
  mkdir -p "$OUT_FW/mediatek"
  cp -a "$FW_REPO/mediatek"/mt76* "$FW_REPO/mediatek"/mt79* "$OUT_FW/mediatek/" 2>/dev/null || true
fi
if [ -d "$FW_REPO/intel" ]; then
  mkdir -p "$OUT_FW/intel"
  cp -a "$FW_REPO/intel"/ibt-* "$OUT_FW/intel/" 2>/dev/null || true
  [ -d "$FW_REPO/intel/iwlwifi" ] && cp -a "$FW_REPO/intel/iwlwifi" "$OUT_FW/intel/"
fi

du -sh "$OUT_FW"
ls -la "$OUT_FW" | head -n 30
