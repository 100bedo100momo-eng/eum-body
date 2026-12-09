# EUM Emulator - core library, CLI and tests.
# Windows release build: MSVC 2022 x64. Linux build is supported for CI/tests.
cmake_minimum_required(VERSION 3.22)
project(eum_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  # /Brepro: deterministic PE timestamps -> reproducible builds (docs/03).
  add_compile_options(/W4 /permissive- /Zc:__cplusplus /Brepro /utf-8)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wshadow)
endif()

add_library(eum_core STATIC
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
)
target_include_directories(eum_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Windows-only pieces: never referenced by the cross-platform tests.
if(WIN32)
  target_sources(eum_core PRIVATE
    src/platform/windows/input_win.cpp
    src/platform/windows/audio_win.cpp
    src/platform/windows/launcher_win.cpp
    src/platform/windows/process_win.cpp
    src/platform/windows/inputpipe_win.cpp
    src/platform/windows/qmp_tcp_win.cpp
  )
  target_link_libraries(eum_core PUBLIC powrprof ole32 uuid avrt shlwapi version psapi user32 gdi32
                                        shell32 advapi32 ws2_32 comdlg32)
  target_compile_definitions(eum_core PUBLIC UNICODE _UNICODE)
  target_sources(eum_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include/eum/win.hpp)
else()
  # The product is Windows-only, but the adb/QMP logic must stay testable on
  # Linux so CI can exercise it against a fake adb and a fake QMP server.
  target_sources(eum_core PRIVATE
    src/platform/posix/process_posix.cpp
    src/platform/posix/qmp_tcp_posix.cpp
  )
endif()

add_executable(eum apps/eum_cli.cpp)
target_link_libraries(eum PRIVATE eum_core)

enable_testing()
add_executable(eum_tests tests/test_main.cpp)
target_link_libraries(eum_tests PRIVATE eum_core)
if(NOT WIN32)
  find_package(Threads REQUIRED)
  target_link_libraries(eum_tests PRIVATE Threads::Threads)
endif()
add_test(NAME core_tests COMMAND eum_tests)

# Sanitizer configuration used by the nightlies.
option(EUM_SANITIZE "Build with ASan+UBSan" OFF)
if(EUM_SANITIZE AND NOT MSVC)
  target_compile_options(eum_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(eum_core PUBLIC -fsanitize=address,undefined)
endif()
