cmake_minimum_required(VERSION 3.24)

project(gnome_live_wallpaper
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)

pkg_check_modules(GSTREAMER REQUIRED IMPORTED_TARGET
    gstreamer-1.0>=1.24
    gstreamer-app-1.0>=1.24
    gstreamer-video-1.0>=1.24
    gstreamer-allocators-1.0>=1.24
)

pkg_check_modules(EGL_RENDER REQUIRED IMPORTED_TARGET
    egl
    glesv2
    gbm
    libdrm
)

pkg_check_modules(MUTTER_GNOME QUIET IMPORTED_TARGET
    mutter-clutter-51
    mutter-cogl-51
    gobject-2.0
    gio-2.0
)

add_library(gwe-common INTERFACE)
target_include_directories(gwe-common
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/native/common
)

add_library(gwe-ipc STATIC
    native/common/ipc_protocol.cpp
)
target_link_libraries(gwe-ipc
    PUBLIC
        gwe-common
)
target_compile_options(gwe-ipc
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_library(gwe-playlist STATIC
    native/daemon/playlist/playlist_controller.cpp
)
target_include_directories(gwe-playlist
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/native/daemon/playlist
)
target_link_libraries(gwe-playlist
    PUBLIC
        gwe-common
)
target_compile_options(gwe-playlist
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(gwe-daemon
    native/daemon/main.cpp
    native/daemon/playback/gstreamer_player.cpp
)
target_include_directories(gwe-daemon
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/native/daemon/playback
        ${CMAKE_CURRENT_SOURCE_DIR}/native/daemon/playlist
)
target_link_libraries(gwe-daemon
    PRIVATE
        gwe-ipc
        gwe-playlist
        PkgConfig::GSTREAMER
)
target_compile_options(gwe-daemon
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(gwe-ipc-unit-test
    native/tests/ipc_unit_test.cpp
)
target_link_libraries(gwe-ipc-unit-test
    PRIVATE
        gwe-ipc
)
target_compile_options(gwe-ipc-unit-test
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(gwe-playlist-unit-test
    native/tests/playlist_unit_test.cpp
)
target_link_libraries(gwe-playlist-unit-test
    PRIVATE
        gwe-playlist
)
target_compile_options(gwe-playlist-unit-test
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(gwe-daemon-integration-test
    native/tests/daemon_integration_test.cpp
)
target_link_libraries(gwe-daemon-integration-test
    PRIVATE
        gwe-ipc
)
target_compile_options(gwe-daemon-integration-test
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_library(gwe-renderer-egl STATIC
    native/renderer/egl/egl_dmabuf_importer.cpp
)
target_include_directories(gwe-renderer-egl
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/egl
)
target_link_libraries(gwe-renderer-egl
    PUBLIC
        gwe-common
        PkgConfig::EGL_RENDER
)
target_compile_options(gwe-renderer-egl
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

if(MUTTER_GNOME_FOUND)
    add_library(gwe-renderer-gnome SHARED
        native/renderer/gnome/dmabuf_content.c
        native/renderer/gnome/frame_client.cpp
    )
    target_include_directories(gwe-renderer-gnome
        PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome
    )
    target_link_libraries(gwe-renderer-gnome
        PUBLIC
            PkgConfig::MUTTER_GNOME
            PkgConfig::EGL_RENDER
        PRIVATE
            gwe-ipc
    )
    # Needed so cogl-texture-2d.h exposes cogl_texture_2d_new_from_egl_image
    target_compile_definitions(gwe-renderer-gnome
        PRIVATE
            HAVE_EGL=1
    )
    target_compile_options(gwe-renderer-gnome
        PRIVATE
            -Wall
            -Wextra
    )
    pkg_get_variable(MUTTER_BASE_LIBDIR libmutter-51 libdir)
    if(NOT MUTTER_BASE_LIBDIR)
        set(MUTTER_BASE_LIBDIR "/usr/lib")
    endif()
    set(MUTTER_PRIVATE_LIBDIR "${MUTTER_BASE_LIBDIR}/mutter-51")

    set_target_properties(gwe-renderer-gnome PROPERTIES
        BUILD_RPATH "${MUTTER_PRIVATE_LIBDIR}"
        INSTALL_RPATH "${MUTTER_PRIVATE_LIBDIR}"
    )
    message(STATUS "Mutter 51 found (${MUTTER_PRIVATE_LIBDIR}): building gwe-renderer-gnome adapter")

    find_program(G_IR_SCANNER g-ir-scanner)
    find_program(G_IR_COMPILER g-ir-compiler)
    if(G_IR_SCANNER AND G_IR_COMPILER)
        set(GWE_GIR "${CMAKE_CURRENT_BINARY_DIR}/GweRenderer-0.1.gir")
        set(GWE_TYPELIB "${CMAKE_CURRENT_BINARY_DIR}/GweRenderer-0.1.typelib")

        set(GWE_GIR_INC_ARGS "")
        foreach(dir IN LISTS MUTTER_GNOME_INCLUDE_DIRS)
            list(APPEND GWE_GIR_INC_ARGS "-I${dir}")
        endforeach()
        foreach(dir IN LISTS EGL_RENDER_INCLUDE_DIRS)
            list(APPEND GWE_GIR_INC_ARGS "-I${dir}")
        endforeach()

        add_custom_command(
            OUTPUT "${GWE_GIR}"
            COMMAND ${CMAKE_COMMAND} -E env
                "LD_LIBRARY_PATH=${CMAKE_CURRENT_BINARY_DIR}:${MUTTER_PRIVATE_LIBDIR}"
                ${G_IR_SCANNER}
                --no-libtool
                --quiet
                --namespace=GweRenderer
                --nsversion=0.1
                --symbol-prefix=gwe
                --identifier-prefix=Gwe
                --include=GObject-2.0
                --include=Gio-2.0
                --include=Cogl-51
                --include=Clutter-51
                --add-include-path=${MUTTER_PRIVATE_LIBDIR}
                --library=gwe-renderer-gnome
                --library-path=${CMAKE_CURRENT_BINARY_DIR}
                --library-path=${MUTTER_PRIVATE_LIBDIR}
                --pkg=gobject-2.0
                --pkg=gio-2.0
                --pkg=mutter-cogl-51
                --pkg=mutter-clutter-51
                --cflags-begin
                -DHAVE_EGL=1
                ${GWE_GIR_INC_ARGS}
                --cflags-end
                --output=${GWE_GIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/dmabuf_content.h
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/dmabuf_content.c
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/frame_client.h
            DEPENDS
                gwe-renderer-gnome
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/dmabuf_content.h
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/dmabuf_content.c
                ${CMAKE_CURRENT_SOURCE_DIR}/native/renderer/gnome/frame_client.h
            COMMENT "Generating GweRenderer-0.1.gir"
            VERBATIM
        )

        add_custom_command(
            OUTPUT "${GWE_TYPELIB}"
            COMMAND ${G_IR_COMPILER}
                --includedir=${MUTTER_PRIVATE_LIBDIR}
                --output=${GWE_TYPELIB}
                ${GWE_GIR}
            DEPENDS "${GWE_GIR}"
            COMMENT "Compiling GweRenderer-0.1.typelib"
            VERBATIM
        )

        add_custom_target(gwe-renderer-gnome-typelib ALL
            DEPENDS "${GWE_TYPELIB}"
        )
        message(STATUS "gobject-introspection found: generating GweRenderer-0.1.typelib")
    else()
        message(STATUS "gobject-introspection not found: skipping GweRenderer-0.1.typelib")
    endif()
else()
    message(STATUS "Mutter 51 not found: skipping gwe-renderer-gnome adapter")
endif()

add_executable(gwe-decode-probe
    native/daemon/probe/main.cpp
)
target_link_libraries(gwe-decode-probe
    PRIVATE
        PkgConfig::GSTREAMER
)
target_compile_options(gwe-decode-probe
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

add_executable(gwe-dmabuf-import-test
    native/tests/dmabuf_import_test.cpp
)
target_link_libraries(gwe-dmabuf-import-test
    PRIVATE
        gwe-renderer-egl
        PkgConfig::GSTREAMER
)
target_compile_options(gwe-dmabuf-import-test
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

include(CTest)
if(BUILD_TESTING)
    add_test(
        NAME probe_help
        COMMAND gwe-decode-probe --help
    )
    add_test(
        NAME dmabuf_import_help
        COMMAND gwe-dmabuf-import-test --help
    )
    add_test(
        NAME ipc_unit_test
        COMMAND gwe-ipc-unit-test
    )
    add_test(
        NAME playlist_unit_test
        COMMAND gwe-playlist-unit-test
    )
    find_program(GJS_BIN gjs)
    if(GJS_BIN AND TARGET gwe-renderer-gnome-typelib)
        add_test(
            NAME gjs_typelib_load
            COMMAND ${CMAKE_COMMAND} -E env
                "GI_TYPELIB_PATH=${CMAKE_CURRENT_BINARY_DIR}:${MUTTER_PRIVATE_LIBDIR}"
                "LD_LIBRARY_PATH=${CMAKE_CURRENT_BINARY_DIR}:${MUTTER_PRIVATE_LIBDIR}"
                ${GJS_BIN} -c
                "imports.gi.versions.GweRenderer='0.1'; const G=imports.gi.GweRenderer; if (!G.DmaBufContent.prototype.update_dmabuf) throw new Error('missing update_dmabuf');"
        )
    endif()
endif()
