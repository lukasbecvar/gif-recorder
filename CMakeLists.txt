cmake_minimum_required(VERSION 3.20)

project(gif-recorder
    VERSION 1.1.0
    DESCRIPTION "Simple animated GIF screen recorder for Wayland and X11"
    LANGUAGES C CXX ASM)

option(ENABLE_WAYLAND "Build the Wayland backend (layer-shell + xdg-desktop-portal/PipeWire)" ON)
option(ENABLE_X11 "Build the X11 backend (Xlib + XShm + XFixes)" ON)
option(ENABLE_TESTS "Build the unit tests" OFF)

# Version shown in the app and used for packages (CI sets it from the git tag)
set(GIFREC_VERSION "${PROJECT_VERSION}" CACHE STRING "Version string of the build")

if(NOT ENABLE_WAYLAND AND NOT ENABLE_X11)
    message(FATAL_ERROR "At least one of ENABLE_WAYLAND / ENABLE_X11 must be enabled")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)

pkg_check_modules(DBUS REQUIRED IMPORTED_TARGET dbus-1)

# --------------------------------------------------------------------------
# Sources
# --------------------------------------------------------------------------
set(SOURCES
    src/main.cpp
    src/app.cpp
    src/config.cpp
    src/control.cpp
    src/recorder.cpp
    src/util.cpp
    src/dbus/dbus.cpp
    src/dbus/portal.cpp
    src/encode/encode_worker.cpp
    src/encode/ffmpeg_encoder.cpp
    src/encode/gif_encoder.cpp
    src/encode/image.cpp
    src/ui/canvas.cpp
    src/ui/font.cpp
    src/ui/icon.cpp
)

# Embedded UI font (DejaVu Sans), linked straight into the binary.
set(FONT_REGULAR ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/DejaVuSans.ttf)
set(FONT_BOLD    ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/DejaVuSans-Bold.ttf)
configure_file(src/ui/font_data.S.in ${CMAKE_CURRENT_BINARY_DIR}/font_data.S @ONLY)
list(APPEND SOURCES ${CMAKE_CURRENT_BINARY_DIR}/font_data.S)
set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/font_data.S APPEND PROPERTY
    OBJECT_DEPENDS ${FONT_REGULAR} ${FONT_BOLD})

add_executable(gif-recorder ${SOURCES})
target_include_directories(gif-recorder PRIVATE src third_party ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(gif-recorder PRIVATE PkgConfig::DBUS Threads::Threads)
target_compile_definitions(gif-recorder PRIVATE
    GIFREC_VERSION="${GIFREC_VERSION}")
target_compile_options(gif-recorder PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wpedantic -Wshadow -Wno-missing-field-initializers>)

# --------------------------------------------------------------------------
# Wayland backend
# --------------------------------------------------------------------------
if(ENABLE_WAYLAND)
    pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-cursor)
    pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
    pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.32)
    pkg_get_variable(WP_DIR wayland-protocols pkgdatadir)
    find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

    set(PROTO_OUT ${CMAKE_CURRENT_BINARY_DIR}/protocols)
    file(MAKE_DIRECTORY ${PROTO_OUT})

    # tablet-v2 moved from unstable/ to stable/ in newer wayland-protocols
    if(EXISTS ${WP_DIR}/stable/tablet/tablet-v2.xml)
        set(TABLET_XML ${WP_DIR}/stable/tablet/tablet-v2.xml)
    else()
        set(TABLET_XML ${WP_DIR}/unstable/tablet/tablet-unstable-v2.xml)
    endif()

    set(PROTOCOLS
        "xdg-shell|${WP_DIR}/stable/xdg-shell/xdg-shell.xml"
        "viewporter|${WP_DIR}/stable/viewporter/viewporter.xml"
        "fractional-scale-v1|${WP_DIR}/staging/fractional-scale/fractional-scale-v1.xml"
        "cursor-shape-v1|${WP_DIR}/staging/cursor-shape/cursor-shape-v1.xml"
        "tablet-v2|${TABLET_XML}"
        "xdg-output-unstable-v1|${WP_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml"
        "wlr-layer-shell-unstable-v1|${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml"
        "xdg-toplevel-icon-v1|${CMAKE_CURRENT_SOURCE_DIR}/protocols/xdg-toplevel-icon-v1.xml"
    )
    foreach(entry ${PROTOCOLS})
        string(REPLACE "|" ";" parts ${entry})
        list(GET parts 0 name)
        list(GET parts 1 xml)
        add_custom_command(
            OUTPUT ${PROTO_OUT}/${name}-client.h ${PROTO_OUT}/${name}.c
            COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${PROTO_OUT}/${name}-client.h
            COMMAND ${WAYLAND_SCANNER} private-code  ${xml} ${PROTO_OUT}/${name}.c
            DEPENDS ${xml}
            COMMENT "Generating Wayland protocol ${name}")
        target_sources(gif-recorder PRIVATE ${PROTO_OUT}/${name}-client.h ${PROTO_OUT}/${name}.c)
    endforeach()

    target_sources(gif-recorder PRIVATE
        src/platform/wayland_platform.cpp
        src/capture/portal_capture.cpp)
    target_compile_definitions(gif-recorder PRIVATE ENABLE_WAYLAND)
    target_link_libraries(gif-recorder PRIVATE PkgConfig::WAYLAND PkgConfig::PIPEWIRE)
endif()

# --------------------------------------------------------------------------
# X11 backend
# --------------------------------------------------------------------------
if(ENABLE_X11)
    pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xext xfixes)
    target_sources(gif-recorder PRIVATE
        src/platform/x11_platform.cpp
        src/capture/x11_capture.cpp)
    target_compile_definitions(gif-recorder PRIVATE ENABLE_X11)
    target_link_libraries(gif-recorder PRIVATE PkgConfig::X11)
endif()

# --------------------------------------------------------------------------
# Tests
# --------------------------------------------------------------------------
if(ENABLE_TESTS)
    enable_testing()
    add_executable(test_gif
        tests/test_gif.cpp
        src/encode/gif_encoder.cpp
        src/encode/image.cpp
        src/config.cpp
        src/util.cpp)
    target_include_directories(test_gif PRIVATE src)
    target_link_libraries(test_gif PRIVATE Threads::Threads)
    target_compile_options(test_gif PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wno-missing-field-initializers)
    add_test(NAME gif_roundtrip COMMAND test_gif)
endif()

# --------------------------------------------------------------------------
# Install
# --------------------------------------------------------------------------
install(TARGETS gif-recorder RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/gif-recorder.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/gif-recorder.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})

# --------------------------------------------------------------------------
# Debian package (cpack -G DEB)
# --------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "gif-recorder")
set(CPACK_PACKAGE_VERSION "${GIFREC_VERSION}")
set(CPACK_PACKAGE_VENDOR "Lukáš Bečvář")
set(CPACK_PACKAGE_CONTACT "Lukáš Bečvář <becvarlukas99@gmail.com>")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Animated GIF screen recorder for Wayland and X11")
set(CPACK_PACKAGE_DESCRIPTION "Record a region of the screen as an animated GIF, or as APNG, WebM or MP4 with ffmpeg. Works on Wayland through layer-shell and xdg-desktop-portal screencasting, and on X11.")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "xdg-desktop-portal, xdg-desktop-portal-kde | xdg-desktop-portal-gnome | xdg-desktop-portal-wlr | xdg-desktop-portal-backend")
set(CPACK_DEBIAN_PACKAGE_SUGGESTS "ffmpeg")
include(CPack)

message(STATUS "")
message(STATUS "gif-recorder ${GIFREC_VERSION}")
message(STATUS "  Build type : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Wayland    : ${ENABLE_WAYLAND}")
message(STATUS "  X11        : ${ENABLE_X11}")
message(STATUS "  Tests      : ${ENABLE_TESTS}")
message(STATUS "")
