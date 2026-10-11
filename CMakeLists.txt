cmake_minimum_required(VERSION 3.19)
project(wave VERSION 0.1.0 LANGUAGES CXX)

# WAVE_DEV_BUILD gives the binary a dev identity: its own config and data tree
# so a debug build cannot read, migrate or corrupt a released build's
# conversations, plus a "[Dev]" window title so two builds are distinguishable
# in a task switcher. Mirrors CORBOMITE_DEV_BUILD in ~/dev/Corbomite.
option(WAVE_DEV_BUILD "Build with dev identity (isolated config/data, [Dev] suffix)" OFF)

# Declared here, before ECM, so our value wins: kde-modules/KDECMakeSettings.cmake
# also declares option(BUILD_TESTING). We want the release preset to be able to
# turn tests off without leaving stale ctest registrations behind.
option(BUILD_TESTING "Build the wave test suite" ON)
option(WAVE_ENABLE_COLLABTEXT_ADOPTION_PROBES
    "Build Wave's optional consumer integration probes against installed collabtext Core" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Tests and the application land side by side under build-<preset>/bin so a
# ctest run and a manual launch are the same few keystrokes apart.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# WebSockets is for T-202's transport. Listed here rather than only in src/wire so that a
# missing component is a configure-time error with a Qt message, instead of `-lQt6::WebSockets`
# reaching the linker as a library *name* — which is what happened, and which fails with a
# message that says nothing about a Qt component.
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Sql Network WebSockets)
qt_standard_project_setup()

find_package(ECM 6.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(GNUInstallDirs)
include(KDEInstallDirs)
include(KDECMakeSettings)

find_package(KF6CoreAddons REQUIRED)
find_package(KF6I18n REQUIRED)
find_package(KF6IconThemes REQUIRED)

if(WAVE_DEV_BUILD)
    message(STATUS "wave: dev identity ON - config/data isolated under wave-dev, window title suffixed [Dev]")
endif()

add_subdirectory(src)

install(TARGETS wave
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${KDE_INSTALL_BINDIR}
)
