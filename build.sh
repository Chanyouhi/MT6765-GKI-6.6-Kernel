#!/usr/bin/env bash
set -euo pipefail

# Build all 40 MT6765/MT6762 GKI 6.6 out-of-tree SoC modules.
# Usage:
#   KDIR=/path/to/gki-6.6-build-dir ./build.sh
# Optional env vars:
#   CROSS_COMPILE (default: aarch64-linux-gnu-)
#   OUT_DIR       (default: ./out)
#   JOBS          (default: nproc)

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
KDIR="${KDIR:?Set KDIR to your prepared android15-6.6 GKI build output directory}"
CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
OUT_DIR="${OUT_DIR:-$REPO_ROOT/out}"
JOBS="${JOBS:-$(nproc)}"

SYM_TMP="$(mktemp -d)"
trap 'rm -rf "$SYM_TMP"' EXIT
COMBINED_SYM="$SYM_TMP/combined.symvers"
: > "$COMBINED_SYM"

build_dir() {
  local sub="$1"
  echo "=== Building $sub ==="
  make -C "$KDIR" \
    M="$REPO_ROOT/$sub" \
    KBUILD_EXTRA_SYMBOLS="$COMBINED_SYM" \
    ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" \
    -j"$JOBS" modules
  if [ -f "$REPO_ROOT/$sub/Module.symvers" ]; then
    cat "$REPO_ROOT/$sub/Module.symvers" >> "$COMBINED_SYM"
  fi
}

build_dir "modules/stage1"
build_dir "modules/extra"
build_dir "modules/stage2/phy_dsi"
build_dir "modules/stage2/cfg80211"
build_dir "modules/stage2"
build_dir "modules/stage2/conn"
build_dir "modules/spm"

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"
find "$REPO_ROOT/modules" -name '*.ko' -exec cp -f {} "$OUT_DIR/" \;

KO_COUNT="$(find "$OUT_DIR" -maxdepth 1 -name '*.ko' | wc -l)"
echo "=== Built $KO_COUNT modules into $OUT_DIR ==="
cp -f "$COMBINED_SYM" "$OUT_DIR/MT6765_SoC.symvers"
ls -1 "$OUT_DIR"/*.ko | sort
