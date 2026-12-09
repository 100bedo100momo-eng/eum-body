#!/usr/bin/env bash
# Portable build for CI/dev boxes without CMake (the Windows release uses
# CMakeLists.txt + MSVC). Produces build/eum and build/eum_tests.
set -euo pipefail
cd "$(dirname "$0")"

CXX=${CXX:-g++}
STD=${STD:--std=c++20}
WARN="-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion"
OPT=${OPT:--O2}
OUT=build
mkdir -p "$OUT"

SOURCES=(
  src/json.cpp
  src/keymap.cpp
  src/input.cpp
  src/config.cpp
  src/vmm.cpp
  src/diagnostics.cpp
  src/adb.cpp
  src/process.cpp
  src/qmp.cpp
  src/quickboot.cpp
  src/quickboot_qmp.cpp
  src/platform/probe.cpp
  src/platform/posix/process_posix.cpp
  src/platform/posix/qmp_tcp_posix.cpp
)

echo "[1/2] building eum CLI"
"$CXX" $STD $OPT $WARN -Iinclude "${SOURCES[@]}" apps/eum_cli.cpp -o "$OUT/eum"

echo "[2/2] building tests"
"$CXX" $STD $OPT $WARN -Iinclude "${SOURCES[@]}" tests/test_main.cpp -o "$OUT/eum_tests" -pthread

echo "done: $OUT/eum  $OUT/eum_tests"
