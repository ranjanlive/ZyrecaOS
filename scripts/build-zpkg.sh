#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 4 ]; then
  echo "Usage: $0 <name> <version> <stage_dir> <description> [depends] [repo_dir]"
  exit 1
fi

NAME="$1"
VER="$2"
STAGE="$3"
DESC="$4"
DEPS="${5:-}"
REPO_DIR="${6:-/mnt/g/CustomOS-Research/repo/x86_64}"
PKG_DIR="$REPO_DIR/packages"
MAX_BYTES="${MAX_BYTES:-26214400}"

[ -d "$STAGE" ] || { echo "Stage dir not found: $STAGE"; exit 1; }
mkdir -p "$PKG_DIR"

WORK_STAGE=$(mktemp -d)
trap 'rm -rf "$WORK_STAGE"' EXIT
cp -a "$STAGE"/. "$WORK_STAGE/"
chmod 0755 "$WORK_STAGE"
for d in bin sbin lib lib64 usr etc boot var; do
  [ -d "$WORK_STAGE/$d" ] && [ ! -L "$WORK_STAGE/$d" ] && chmod 0755 "$WORK_STAGE/$d"
done

cat << EOF > "$WORK_STAGE/PKGINFO"
name=$NAME
version=$VER
arch=x86_64
depends=$DEPS
desc=$DESC
EOF

FILENAME="${NAME}-${VER}-x86_64.zpkg"
OUT_FILE="$PKG_DIR/$FILENAME"
# Omit top-level '.' entry so extracting onto '/' never alters '/' permissions
(cd "$WORK_STAGE" && find . -mindepth 1 -maxdepth 1 -printf '%P\0' | XZ_OPT="${XZ_OPT:--T0}" tar --null --owner=0 --group=0 -cJf "$OUT_FILE" --files-from=-)

BYTES=$(stat -c%s "$OUT_FILE")
if [ "${ALLOW_OVERSIZE:-0}" != "1" ] && [ "$BYTES" -ge "$MAX_BYTES" ]; then
  echo "ERROR: $OUT_FILE ($BYTES bytes) exceeds Cloudflare Pages 25 MiB ($MAX_BYTES bytes) limit!"
  rm -f "$OUT_FILE"
  exit 1
fi
SHA=$(sha256sum "$OUT_FILE" | awk '{print $1}')

INDEX="$REPO_DIR/INDEX.txt"
TMP_IDX=$(mktemp)
if [ -f "$INDEX" ]; then
  awk -F'|' -v n="$NAME" '!/^#/ && NF >= 7 && $1 != n { print }' "$INDEX" > "$TMP_IDX" || true
fi
{
  echo "# ZyrecaOS x86_64 Package Index (os.zyreca.com)"
  echo "# Format: name|version|bytes|sha256|depends|desc|filename"
  cat "$TMP_IDX" 2>/dev/null || true
  echo "$NAME|$VER|$BYTES|$SHA|$DEPS|$DESC|$FILENAME"
} | awk '!seen[$0]++' > "$INDEX"
rm -f "$TMP_IDX"

(cd "$PKG_DIR" && sha256sum *.zpkg > SHA256SUMS.txt)

PUB_SRC="/mnt/g/CustomOS-Research/src/zpkg/zyreca-repo.pub"
[ -f "$PUB_SRC" ] && cp "$PUB_SRC" "$REPO_DIR/zyreca-repo.pub"

SIGN_KEY="${ZPKG_SIGN_KEY:-$HOME/linux-os/keys/zyreca-repo.priv}"
[ -f "$SIGN_KEY" ] || SIGN_KEY="/mnt/g/CustomOS-Research/.keys/zyreca-repo.priv"
if [ -f "$SIGN_KEY" ] && command -v openssl >/dev/null 2>&1; then
  openssl pkeyutl -sign -inkey "$SIGN_KEY" -rawin -in "$INDEX" -out "$REPO_DIR/INDEX.txt.sig"
  echo "Packaged $OUT_FILE ($BYTES bytes, sha256=$SHA, Ed25519 signed)"
else
  echo "Packaged $OUT_FILE ($BYTES bytes, sha256=$SHA, unsigned)"
fi
