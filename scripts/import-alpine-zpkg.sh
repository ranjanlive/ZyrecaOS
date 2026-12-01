#!/usr/bin/env bash
set -euo pipefail

# apk2zpkg - Convert Alpine Linux (v3.21 musl 1.2.5 x86_64) .apk packages into ZyrecaOS .zpkg
# Compatible with ZyrecaOS dynamic musl 1.2.5 runtime (/lib/ld-musl-x86_64.so.1 -> /usr/lib/libc.so).

ALPINE_BRANCH="${ALPINE_BRANCH:-v3.21}"
ALPINE_ARCH="x86_64"
ALPINE_MIRROR="${ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine/${ALPINE_BRANCH}}"
REPO_DIR="${REPO_DIR:-/mnt/g/CustomOS-Research/repo/x86_64}"
ZPKG_NAME_OVERRIDE=""
ZPKG_DEPS_OVERRIDE=""
INPUT=""

usage() {
  cat << 'EOF'
apk2zpkg (import-alpine-zpkg.sh) - Convert Alpine musl 1.2.5 .apk to ZyrecaOS .zpkg

Usage:
  scripts/import-alpine-zpkg.sh <file.apk | pkgname> [--repo-sub main|community]
                                [--name zyreca_name] [--depends d1,d2] [--out-repo dir]

Examples:
  scripts/import-alpine-zpkg.sh jq --depends musl-libc
  scripts/import-alpine-zpkg.sh /tmp/ripgrep-14.1.1-r0.apk --name ripgrep --depends musl-libc
EOF
}

ALPINE_SUB="main"
while [ "$#" -gt 0 ]; do
  case "$1" in
    --repo-sub) ALPINE_SUB="${2:-main}"; shift 2 ;;
    --name) ZPKG_NAME_OVERRIDE="${2:-}"; shift 2 ;;
    --depends) ZPKG_DEPS_OVERRIDE="${2:-}"; shift 2 ;;
    --out-repo) REPO_DIR="${2:-}"; shift 2 ;;
    -h|--help) usage; exit 0 ;;
    *)
      if [ -z "$INPUT" ]; then
        INPUT="$1"
        shift
      else
        echo "Unexpected argument: $1"
        usage
        exit 1
      fi
      ;;
  esac
done

[ -n "$INPUT" ] || { usage; exit 1; }

WORK_TMP=$(mktemp -d)
trap 'rm -rf "$WORK_TMP"' EXIT

APK_FILE=""
if [ -f "$INPUT" ]; then
  APK_FILE="$INPUT"
else
  echo "Fetching Alpine ${ALPINE_BRANCH}/${ALPINE_SUB} APKINDEX..."
  IDX_TGZ="$WORK_TMP/APKINDEX.tar.gz"
  curl -fsSL --connect-timeout 15 \
    "${ALPINE_MIRROR}/${ALPINE_SUB}/${ALPINE_ARCH}/APKINDEX.tar.gz" -o "$IDX_TGZ"
  tar -xzf "$IDX_TGZ" -C "$WORK_TMP" APKINDEX
  VER_FOUND=$(awk -v p="$INPUT" '
    BEGIN { RS=""; FS="\n" }
    {
      name=""; ver=""
      for (i=1; i<=NF; i++) {
        if ($i ~ /^P:/) name = substr($i, 3)
        if ($i ~ /^V:/) ver = substr($i, 3)
      }
      if (name == p) { print ver; exit }
    }
  ' "$WORK_TMP/APKINDEX")
  [ -n "$VER_FOUND" ] || { echo "Package '$INPUT' not found in Alpine ${ALPINE_BRANCH}/${ALPINE_SUB}!"; exit 1; }
  APK_URL="${ALPINE_MIRROR}/${ALPINE_SUB}/${ALPINE_ARCH}/${INPUT}-${VER_FOUND}.apk"
  echo "Downloading $APK_URL ..."
  APK_FILE="$WORK_TMP/${INPUT}-${VER_FOUND}.apk"
  curl -fL --connect-timeout 15 "$APK_URL" -o "$APK_FILE"
fi

STAGE="$WORK_TMP/stage"
mkdir -p "$STAGE"
# Alpine .apk files can contain concatenated gzip streams (signature + control + data); gzip -d handles all streams cleanly.
gzip -dc "$APK_FILE" | tar -xf - -C "$STAGE"

[ -f "$STAGE/.PKGINFO" ] || { echo "Missing .PKGINFO inside $APK_FILE"; exit 1; }
PNAME=$(awk -F' = ' '$1=="pkgname"{print $2; exit}' "$STAGE/.PKGINFO")
PVER=$(awk -F' = ' '$1=="pkgver"{print $2; exit}' "$STAGE/.PKGINFO" | sed 's/-r[0-9]*$//')
PDESC=$(awk -F' = ' '$1=="pkgdesc"{print $2; exit}' "$STAGE/.PKGINFO")
[ -n "$ZPKG_NAME_OVERRIDE" ] && PNAME="$ZPKG_NAME_OVERRIDE"
[ -n "$PDESC" ] || PDESC="Imported Alpine musl 1.2.5 package ($PNAME)"

DEPS="$ZPKG_DEPS_OVERRIDE"
if [ -z "$DEPS" ]; then
  DEPS="musl-libc"
fi

# Remove Alpine control metadata before packing .zpkg
rm -f "$STAGE"/.PKGINFO "$STAGE"/.SIGN.* "$STAGE"/.pre-* "$STAGE"/.post-* "$STAGE"/.trigger

echo "Converting $PNAME ($PVER) [deps=$DEPS] -> ZyrecaOS .zpkg ..."
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  "$PNAME" "$PVER" "$STAGE" "$PDESC" "$DEPS" "$REPO_DIR"
