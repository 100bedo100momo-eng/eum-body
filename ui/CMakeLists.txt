# EUM Emulator - Qt 6 Quick front-end.
cmake_minimum_required(VERSION 3.22)
project(eum_ui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Quick Gui Core)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(eum_ui
  src/main.cpp
  src/backend.cpp
  src/backend.hpp
)

# QML module: engine.loadFromModule("Eum", "Main")
qt_add_qml_module(eum_ui
  URI Eum
  VERSION 1.0
  QML_FILES
    qml/Main.qml
    qml/KeyMapper.qml
    qml/Settings.qml
    qml/Diagnostics.qml
    qml/FirstRun.qml
)

target_link_libraries(eum_ui PRIVATE eum_core Qt6::Quick Qt6::Gui Qt6::Core)

# LGPLv3 compliance: dynamic linking only, no static Qt in distributed builds.
if(MSVC)
  set_target_properties(eum_ui PROPERTIES WIN32_EXECUTABLE TRUE)
endif()
