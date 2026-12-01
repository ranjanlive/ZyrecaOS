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

[ -d "$STAGE" ] || { echo "Stage dir not found: $STAGE"; exit 1; }
mkdir -p "$PKG_DIR"

WORK_STAGE=$(mktemp -d)
trap 'rm -rf "$WORK_STAGE"' EXIT
cp -a "$STAGE"/. "$WORK_STAGE/"

cat << EOF > "$WORK_STAGE/PKGINFO"
name=$NAME
version=$VER
arch=x86_64
depends=$DEPS
desc=$DESC
EOF

FILENAME="${NAME}-${VER}-x86_64.zpkg"
OUT_FILE="$PKG_DIR/$FILENAME"
tar --owner=0 --group=0 -C "$WORK_STAGE" -cJf "$OUT_FILE" .

BYTES=$(stat -c%s "$OUT_FILE")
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
echo "Packaged $OUT_FILE ($BYTES bytes, sha256=$SHA)"
