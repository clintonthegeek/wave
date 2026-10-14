cmake_minimum_required(VERSION 3.19)
project(wave VERSION 0.1.0 LANGUAGES CXX)

# Release identity is tied to the exact source revision. A dirty worktree is
# marked in both the executable and installed manifest so two builds sharing a
# semantic version cannot be mistaken for the same provider/client pair.
set(WAVE_BUILD_COMMIT "" CACHE STRING "Exact source commit recorded in build identity")
if(NOT WAVE_BUILD_COMMIT)
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_SOURCE_DIR}" rev-parse HEAD
            OUTPUT_VARIABLE WAVE_BUILD_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _wave_git_result ERROR_QUIET)
        if(NOT _wave_git_result EQUAL 0)
            set(WAVE_BUILD_COMMIT "unknown")
        endif()
    else()
        set(WAVE_BUILD_COMMIT "unknown")
    endif()
endif()
set(WAVE_BUILD_DIRTY 0)
if(WAVE_BUILD_COMMIT STREQUAL "unknown")
    set(WAVE_BUILD_DIRTY 1)
elseif(GIT_FOUND)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_SOURCE_DIR}" status --porcelain
        OUTPUT_VARIABLE _wave_git_status OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _wave_status_result ERROR_QUIET)
    if(NOT _wave_status_result EQUAL 0 OR NOT _wave_git_status STREQUAL "")
        set(WAVE_BUILD_DIRTY 1)
    endif()
endif()
set(WAVE_BUILD_ID "${PROJECT_VERSION}+${WAVE_BUILD_COMMIT}")
if(WAVE_BUILD_DIRTY)
    string(APPEND WAVE_BUILD_ID ".dirty")
endif()

# WAVE_DEV_BUILD gives the binary a dev identity: its own config and data tree
# so a debug build cannot read, migrate or corrupt a released build's
# conversations, plus a "[Dev]" window title so two builds are distinguishable
# in a task switcher. Mirrors CORBOMITE_DEV_BUILD in ~/dev/Corbomite.
option(WAVE_DEV_BUILD "Build with dev identity (isolated config/data, [Dev] suffix)" OFF)

# Declared here, before ECM, so our value wins: kde-modules/KDECMakeSettings.cmake
# also declares option(BUILD_TESTING). We want the release preset to be able to
# turn tests off without leaving stale ctest registrations behind.
option(BUILD_TESTING "Build the wave test suite" ON)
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
find_package(ICU REQUIRED COMPONENTS uc)
find_package(QXmppQt6 1.16 REQUIRED)
qt_standard_project_setup()

find_package(ECM 6.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(GNUInstallDirs)
include(KDEInstallDirs)
include(KDECMakeSettings)

configure_file(config/build-info.json.in ${CMAKE_CURRENT_BINARY_DIR}/wave-build-info.json @ONLY)

# The service install is relocatable within its prefix. QXmpp is pinned and
# patched by scripts/build-qxmpp-patched.sh; install its runtime SONAME beside
# wave-server rather than baking the developer's build-deps path into RPATH.
set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH FALSE)
if(TARGET QXmpp::QXmpp)
    get_property(_qxmpp_configs TARGET QXmpp::QXmpp PROPERTY IMPORTED_CONFIGURATIONS)
    set(_qxmpp_location "")
    set(_qxmpp_soname "")
    foreach(_config IN LISTS _qxmpp_configs)
        string(TOUPPER "${_config}" _config_upper)
        get_target_property(_qxmpp_location QXmpp::QXmpp "IMPORTED_LOCATION_${_config_upper}")
        get_target_property(_qxmpp_soname QXmpp::QXmpp "IMPORTED_SONAME_${_config_upper}")
        if(_qxmpp_location)
            break()
        endif()
    endforeach()
    if(NOT _qxmpp_location)
        get_target_property(_qxmpp_location QXmpp::QXmpp IMPORTED_LOCATION)
        get_target_property(_qxmpp_soname QXmpp::QXmpp IMPORTED_SONAME)
    endif()
    if(_qxmpp_location AND _qxmpp_soname)
        install(FILES "${_qxmpp_location}" DESTINATION "${CMAKE_INSTALL_LIBDIR}"
                RENAME "${_qxmpp_soname}")
    else()
        message(FATAL_ERROR "QXmpp::QXmpp must expose its runtime location and SONAME")
    endif()
endif()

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
install(TARGETS wave-server RUNTIME DESTINATION ${KDE_INSTALL_BINDIR})
configure_file(systemd/wave-server.service.in ${CMAKE_CURRENT_BINARY_DIR}/wave-server.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wave-server.service DESTINATION ${CMAKE_INSTALL_LIBDIR}/systemd/system)
install(FILES config/wave.env.example DESTINATION ${CMAKE_INSTALL_DATADIR}/wave)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/wave-build-info.json
        DESTINATION ${CMAKE_INSTALL_DATADIR}/wave RENAME build-info.json)
