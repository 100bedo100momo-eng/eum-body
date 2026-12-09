#!/usr/bin/env bash
# EUM Emulator - build the real Windows binaries from Linux/macOS using Zig.
#
# Why this exists: it is the only Windows build path that can be reproduced and
# verified on a machine without Visual Studio, so CI and contributors get the
# same bytes. The MSVC path (CMake + VS 2022) is the primary supported one; this
# script is the fallback, and it is what produced the published artifacts.
#
#   pip install --break-system-packages ziglang
#   ./scripts/build-windows-cross.sh
#
# Output: dist/eum_ui.exe, dist/eum.exe, dist/eum_tests.exe (+ SHA256SUMS)
set -euo pipefail
cd "$(dirname "$0")/.."

ZIG="${ZIG:-}"
if [ -z "$ZIG" ]; then
    if command -v zig >/dev/null 2>&1; then
        ZIG="$(command -v zig)"
    else
        ZIG="$(python3 -c 'import ziglang,os;print(os.path.join(os.path.dirname(ziglang.__file__),"zig"))' 2>/dev/null || true)"
    fi
fi
[ -n "$ZIG" ] && [ -x "$ZIG" ] || { echo "zig not found: pip install ziglang" >&2; exit 1; }

CORE_SRC=(
  core/src/json.cpp
  core/src/keymap.cpp
  core/src/input.cpp
  core/src/config.cpp
  core/src/vmm.cpp
  core/src/diagnostics.cpp
  core/src/platform/probe.cpp
  core/src/adb.cpp
  core/src/process.cpp
  core/src/qmp.cpp
  core/src/quickboot.cpp
  core/src/quickboot_qmp.cpp
  core/src/platform/windows/input_win.cpp
  core/src/platform/windows/launcher_win.cpp
  core/src/platform/windows/process_win.cpp
  core/src/platform/windows/inputpipe_win.cpp
  core/src/platform/windows/qmp_tcp_win.cpp
)

# audio_win.cpp is MSVC-only for now: it uses <wrl/client.h>, which the mingw
# headers do not ship. The WASAPI sink is compiled by the CMake/MSVC build.
FLAGS=(-target x86_64-windows-gnu -std=c++20 -O2 -DUNICODE -D_UNICODE
       -Icore/include -static -Wall -Wextra)
LIBS=(-luser32 -lgdi32 -lshell32 -lole32 -ladvapi32 -lpsapi -luuid -lpowrprof
      -lws2_32 -lcomdlg32)

mkdir -p dist

echo "[1/3] eum_ui.exe (GUI)"
"$ZIG" c++ "${FLAGS[@]}" "${CORE_SRC[@]}" app/win32/main.cpp \
    -o dist/eum_ui.exe "${LIBS[@]}" -municode -Wl,--subsystem,windows

echo "[2/3] eum.exe (CLI)"
"$ZIG" c++ "${FLAGS[@]}" "${CORE_SRC[@]}" core/apps/eum_cli.cpp -o dist/eum.exe "${LIBS[@]}"

echo "[3/3] eum_tests.exe"
"$ZIG" c++ "${FLAGS[@]}" "${CORE_SRC[@]}" core/tests/test_main.cpp -o dist/eum_tests.exe "${LIBS[@]}"

rm -f dist/*.pdb
cp README.md THIRD_PARTY_LICENSES.md LICENSE dist/
( cd dist && sha256sum eum_ui.exe eum.exe eum_tests.exe > SHA256SUMS )

echo
ls -lh dist/*.exe
echo "artifacts in dist/ (Win10+ / Win11 x64; imports only OS DLLs)"
