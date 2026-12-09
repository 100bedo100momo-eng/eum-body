#!/usr/bin/env bash
# EUM Emulator - fetch + build a minimal Android 11 (API 30) x86_64 system image.
#
# RUN THIS ON A LINUX BUILD HOST, NOT in a CI container:
#   >= 8 cores, >= 16 GB RAM (32 recommended), >= 250 GB free (400 recommended).
# Expect 1-3 hours for the first sync+build, and roughly 700 GB of downloads.
#
# License note: this script builds AOSP (Apache-2.0). It does NOT fetch
# libndk_translation -- that component is proprietary and its redistribution is
# restricted (see docs/03-image-build.md and docs/01 section 4).
set -euo pipefail

BRANCH="${AOSP_BRANCH:-android-11.0.0_r48}"
OUT_DIR="${AOSP_DIR:-$HOME/aosp}"
JOBS="${JOBS:-$(nproc)}"

echo "== EUM image build =="
echo "branch : $BRANCH"
echo "dir    : $OUT_DIR"
echo "jobs   : $JOBS"

command -v repo >/dev/null || {
  echo "repo tool missing. Install it:" >&2
  echo "  mkdir -p ~/bin && curl https://storage.googleapis.com/git-repo-downloads/repo > ~/bin/repo && chmod +x ~/bin/repo && export PATH=\$HOME/bin:\$PATH" >&2
  exit 1
}

mkdir -p "$OUT_DIR"
cd "$OUT_DIR"

if [ ! -d .repo ]; then
  repo init -u https://android.googlesource.com/platform/manifest -b "$BRANCH" --depth=1
fi
repo sync -c -j"$JOBS" --no-tags --optimized-fetch --force-sync

# Apply the EUM minimal device overlay (packages/props). Copy rather than
# symlink so the tree stays self-contained for reproducible builds.
SELF_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p device/eum/minimal
cp -f "$SELF_DIR/device/eum/"*.mk device/eum/minimal/

source build/envsetup.sh
# aosp_x86_64 keeps GApps out by construction; the overlay then strips the rest.
lunch aosp_x86_64-userdebug

# Deterministic output.
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-1700000000}"

make -j"$JOBS" systemimage

IMG="out/target/product/generic_x86_64/system.img"
[ -f "$IMG" ] || { echo "system.img not found at $IMG" >&2; exit 1; }

echo "== converting to qcow2 =="
qemu-img convert -O qcow2 -c "$IMG" "$OUT_DIR/system.qcow2"
ls -lh "$IMG" "$OUT_DIR/system.qcow2"

cat <<'EOF'

Next steps:
  1. Check the native bridge:
       adb shell getprop ro.dalvik.vm.native.bridge
       adb shell getprop ro.product.cpu.abilist
     If ARM ABIs are missing, the image cannot run ARM games -- see
     docs/03-image-build.md section 3 before going further.
  2. Drop system.qcow2 into %LOCALAPPDATA%\EUM\images\ (or the installer's
     images/ folder when the license allows redistribution).
EOF
