# EUM Emulator - top-level build.
#
#   Windows (MSVC):  cmake -S . -B build -A x64 && cmake --build build --config Release
#   Linux (CI):      cmake -S . -B build && cmake --build build && ctest --test-dir build
#
# Products:
#   eum.exe     console CLI (doctor / plan / keymap / bench / abi)
#   eum_ui.exe  native Win32 GUI (Windows only)
#   eum_tests   dependency-free test suite
cmake_minimum_required(VERSION 3.22)
project(EUM VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(EUM_WITH_QT "Build the Qt Quick front-end (requires Qt 6.5+)" OFF)

if(MSVC)
  # Static CRT: the shipped exe must run on a clean Windows install with no
  # VC++ redistributable and no DLL next to it.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
  add_compile_options(/W4 /permissive- /Zc:__cplusplus /utf-8 /Brepro)
  add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
                          WINVER=0x0A00 _WIN32_WINNT=0x0A00)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wshadow)
endif()

add_subdirectory(core)

if(WIN32)
  add_executable(eum_ui WIN32 app/win32/main.cpp)
  target_link_libraries(eum_ui PRIVATE eum_core user32 gdi32 shell32 ole32 advapi32 psapi)
  set_target_properties(eum_ui PROPERTIES OUTPUT_NAME "eum_ui")
  # Release metadata for the About box / file properties.
  target_compile_definitions(eum_ui PRIVATE EUM_VERSION="${PROJECT_VERSION}")
endif()

if(EUM_WITH_QT)
  add_subdirectory(ui)
endif()

include(CPack)
set(CPACK_PACKAGE_NAME "EUM")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_GENERATOR "ZIP")
