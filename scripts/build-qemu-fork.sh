#!/usr/bin/env bash
# Build the EUM QEMU fork: upstream QEMU 8.2.0 + the two EUM patches
#   qemu-patch/0001-*  eum-input chardev (low latency touch/key injection)
#   qemu-patch/0002-*  WASAPI audio backend
#
# This script does not pretend to work everywhere. It requires a real machine:
#   * Windows 10/11 + MSYS2 (recommended, this is what the shipped build uses)
#   * or Linux with a mingw-w64 cross toolchain + win32 glib/pixman (hard mode)
# See docs/11-qemu-fork-build.md for the full dependency list and the reasons.
#
# Usage:
#   ./scripts/build-qemu-fork.sh                 # autodetect platform
#   QEMU_SRC=/path/to/qemu ./scripts/build-qemu-fork.sh
#   ./scripts/build-qemu-fork.sh --cross         # force the mingw cross path
#
# Output: $QEMU_OUT (default ./qemu) containing qemu-system-x86_64.exe plus the
# runtime DLLs it needs. That directory is what the EUM UI looks for.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
QEMU_TAG="${QEMU_TAG:-v8.2.0}"
QEMU_SRC="${QEMU_SRC:-$ROOT/build/qemu-8.2.0}"
QEMU_OUT="${QEMU_OUT:-$ROOT/qemu}"
JOBS="${JOBS:-$( (nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4) )}"
CROSS=0
[ "${1:-}" = "--cross" ] && CROSS=1

say()  { printf '\n== %s\n' "$*"; }
warn() { printf '[warn] %s\n' "$*" >&2; }
die()  { printf '[error] %s\n' "$*" >&2; exit 1; }

# ---------------------------------------------------------------- platform
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOST=windows ;;
    Linux)                HOST=linux ;;
    *)                    die "unsupported host $(uname -s); build on Windows/MSYS2 or Linux" ;;
esac
if [ "$HOST" = windows ]; then
    CROSS=0
    command -v gcc >/dev/null || die "no gcc: run this from the MSYS2 'MINGW64' shell, not cmd.exe"
fi

# ---------------------------------------------------------------- source tree
if [ ! -f "$QEMU_SRC/meson.build" ]; then
    say "fetching QEMU $QEMU_TAG into $QEMU_SRC"
    mkdir -p "$(dirname "$QEMU_SRC")"
    url="https://codeload.github.com/qemu/qemu/tar.gz/refs/tags/${QEMU_TAG}"
    tmp="$QEMU_SRC.tar.gz.part"
    curl -fL --retry 3 -o "$tmp" "$url"
    mkdir -p "$QEMU_SRC"
    tar xzf "$tmp" -C "$QEMU_SRC" --strip-components=1
    rm -f "$tmp"
fi

# ---------------------------------------------------------------- patches
if grep -q "TYPE_CHARDEV_EUM_INPUT" "$QEMU_SRC/include/chardev/char.h" 2>/dev/null; then
    say "patches already applied to $QEMU_SRC"
else
    say "applying EUM patches"
    if git -C "$QEMU_SRC" rev-parse --git-dir >/dev/null 2>&1; then
        apply() { git -C "$QEMU_SRC" apply "$1"; }
        check() { git -C "$QEMU_SRC" apply --check --whitespace=error-all "$1"; }
    else
        apply() { ( cd "$QEMU_SRC" && patch -p1 --batch --forward <"$1" ); }
        check() { ( cd "$QEMU_SRC" && patch -p1 --dry-run --forward <"$1" ); }
    fi
    for p in "$ROOT"/qemu-patch/[0-9]*.patch; do
        check "$p" || die "$(basename "$p") does not apply; wrong QEMU_TAG?"
        apply "$p"
        say "applied $(basename "$p")"
    done
fi

# ---------------------------------------------------------------- toolchain
if [ "$CROSS" = 1 ]; then
    cross_prefix="${CROSS_PREFIX:-x86_64-w64-mingw32-}"
    command -v "${cross_prefix}gcc" >/dev/null \
        || die "missing ${cross_prefix}gcc (apt install mingw-w64)"
    command -v pkg-config >/dev/null || die "missing pkg-config"
    pkg-config --exists glib-2.0 || die "missing win32 glib-2.0 development files"
    pkg-config --exists pixman-1 || die "missing win32 pixman-1 development files"
fi

if ! command -v meson >/dev/null; then
    warn "meson not found, trying 'python3 -m pip install --user meson ninja'"
    python3 -m pip install --user meson ninja || die "install meson and ninja first"
    export PATH="$HOME/.local/bin:$PATH"
fi
command -v ninja >/dev/null || die "ninja is required (pacman -S ninja / apt install ninja-build)"

# ---------------------------------------------------------------- configure
BUILD_DIR="$QEMU_SRC/build-eum"
CONFIGURE_FLAGS=(
    --target-list=x86_64-softmmu
    --disable-docs
    --disable-tools
    --disable-guest-agent
    --disable-vnc
    --disable-gtk
    --disable-sdl
    --disable-curses
    --disable-capstone
    --disable-debug-info
    --enable-slirp
    --enable-wasapi          # patch 0002
    --enable-werror=no
)
if [ "$HOST" = windows ]; then
    CONFIGURE_FLAGS+=( --enable-whpx --enable-dsound )
else
    # Cross build: no WHPX headers, the accelerator is resolved at runtime.
    CONFIGURE_FLAGS+=( --cross-prefix="${cross_prefix:-x86_64-w64-mingw32-}" --cpu=x86_64 )
fi

say "configuring ($HOST$( [ "$CROSS" = 1 ] && echo ', cross' ))"
# QEMU refuses to reuse a build dir configured for another target/platform.
if [ -f "$BUILD_DIR/build.ninja" ] && [ "${RECONFIGURE:-0}" != 1 ]; then
    say "reusing existing build dir $BUILD_DIR (RECONFIGURE=1 to wipe)"
else
    rm -rf "$BUILD_DIR"
    mkdir -p "$BUILD_DIR"
    ( cd "$BUILD_DIR" && "$QEMU_SRC/configure" "${CONFIGURE_FLAGS[@]}" )
fi

# ---------------------------------------------------------------- build
say "building with $JOBS jobs"
ninja -C "$BUILD_DIR" qemu-system-x86_64.exe

EXE="$BUILD_DIR/qemu-system-x86_64.exe"
[ -f "$EXE" ] || die "build produced no $EXE"
mkdir -p "$QEMU_OUT"
cp -f "$EXE" "$QEMU_OUT/"

# ---------------------------------------------------------------- runtime DLLs
if [ "$HOST" = windows ]; then
    say "collecting runtime DLLs"
    for dll in $(ldd "$QEMU_OUT/qemu-system-x86_64.exe" \
                 | awk '/=> \\/|\\/mingw64\\//{print $3}' | sort -u); do
        [ -f "$dll" ] && cp -f "$dll" "$QEMU_OUT/"
    done
fi

# ---------------------------------------------------------------- verify
say "verifying the patched features are compiled in"
if [ "$HOST" = windows ]; then
    if "$QEMU_OUT/qemu-system-x86_64.exe" -chardev help 2>&1 | grep -q "eum-input"; then
        say "eum-input chardev: present"
    else
        die "eum-input chardev missing from the binary (patch 0001 not compiled?)"
    fi
    if "$QEMU_OUT/qemu-system-x86_64.exe" -audiodev help 2>&1 | grep -q "wasapi"; then
        say "wasapi audiodev: present"
    else
        warn "wasapi audiodev missing from -audiodev help (patch 0002); audio will fall back to dsound"
    fi
else
    warn "cross build: cannot execute the PE here, run the checks on Windows"
fi

cat <<EOF

== done
binary : $QEMU_OUT/qemu-system-x86_64.exe
size   : $(wc -c <"$QEMU_OUT/qemu-system-x86_64.exe") bytes

Run it through the EUM UI (it looks for .\\qemu\\qemu-system-x86_64.exe) or by hand:

  qemu-system-x86_64.exe -accel whpx,kernel-irqchip=off \\
    -m 2048 -smp 2 -machine q35 \\
    -chardev eum-input,id=in0,path=\\\\.\\pipe\\eum-input-main,poll-us=250 \\
    -device virtio-multitouch-pci -device virtio-keyboard-pci \\
    -audiodev wasapi,id=snd,buffer-ms=10 -device intel-hda -device hda-duplex,audiodev=snd \\
    -drive file=system.qcow2,if=virtio,format=qcow2
EOF
