cmake_minimum_required(VERSION 3.24)
project(tiklite VERSION 1.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(WIN32)
    set(DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.deps" CACHE PATH "Path to downloaded OBS/Qt6 SDK deps")
    set(QT6_DIR "${DEPS_DIR}/qt6" CACHE PATH "Path to OBS-matched Qt6 SDK")
    set(OBS_HEADERS_DIR "${DEPS_DIR}/obs-studio-33.0.3" CACHE PATH "Path to OBS headers")
    set(OBS_LIBS_DIR "${DEPS_DIR}/obs-libs" CACHE PATH "Path to obs.lib and obs-frontend-api.lib")
    set(RUST_LIB_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../target/release/tiklite_engine.lib" CACHE FILEPATH "Path to Rust staticlib")
    list(APPEND CMAKE_PREFIX_PATH "${QT6_DIR}")
else()
    set(RUST_LIB_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../target/release/libtiklite_engine.a" CACHE FILEPATH "Path to Rust staticlib")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

add_library(tiklite MODULE
    task-pool.hpp
    event-bus.hpp
    event-bus.cpp
    obs-service.hpp
    obs-service.cpp
    broadcast-dialog.hpp
    broadcast-dialog.cpp
    chat-dock.hpp
    chat-dock.cpp
    stream-settings-view.hpp
    stream-settings-view.cpp
    update-ui.hpp
    update-ui.cpp
    obs-integration.hpp
    obs-integration.cpp
    module-entry.cpp
    tiklite-ffi.h
)

set_target_properties(tiklite PROPERTIES
    PREFIX ""
    OUTPUT_NAME "tiklite"
)

if(WIN32)
    set(OBS_FRONTEND_INCLUDE_DIR "${OBS_HEADERS_DIR}/frontend/api")
    if(NOT EXISTS "${OBS_FRONTEND_INCLUDE_DIR}/obs-frontend-api.h")
        set(OBS_FRONTEND_INCLUDE_DIR "${OBS_HEADERS_DIR}/UI/obs-frontend-api")
    endif()

    target_include_directories(tiklite PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${OBS_HEADERS_DIR}/libobs"
        "${OBS_FRONTEND_INCLUDE_DIR}"
    )

    target_link_libraries(tiklite PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        "${OBS_LIBS_DIR}/obs.lib"
        "${OBS_LIBS_DIR}/obs-frontend-api.lib"
        "${RUST_LIB_PATH}"
        ws2_32
        bcrypt
        userenv
        ntdll
        advapi32
        crypt32
        secur32
        ncrypt
        shell32
        ole32
    )

    if(MSVC)
        target_compile_options(tiklite PRIVATE /W3 /utf-8 /EHsc)
        if(Qt6_VERSION VERSION_LESS "6.6.0")
            target_compile_options(tiklite PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/msvc-qt65-compat.hpp")
        endif()
    endif()
else()
    find_path(OBS_INCLUDE_DIR
        NAMES obs-module.h
        PATH_SUFFIXES obs
        HINTS /usr/include /usr/local/include /usr/include/x86_64-linux-gnu
    )
    find_path(OBS_FRONTEND_INCLUDE_DIR
        NAMES obs-frontend-api.h
        PATH_SUFFIXES obs obs/ui
        HINTS /usr/include /usr/local/include /usr/include/x86_64-linux-gnu "${OBS_INCLUDE_DIR}"
    )
    find_library(OBS_LIB NAMES obs HINTS /usr/lib /usr/lib/x86_64-linux-gnu /usr/local/lib)
    find_library(OBS_FRONTEND_LIB NAMES obs-frontend-api HINTS /usr/lib /usr/lib/x86_64-linux-gnu /usr/local/lib)

    if(NOT OBS_INCLUDE_DIR OR NOT OBS_FRONTEND_INCLUDE_DIR OR NOT OBS_LIB OR NOT OBS_FRONTEND_LIB)
        message(FATAL_ERROR "libobs / obs-frontend-api development files not found. Install libobs-dev on Ubuntu.")
    endif()

    target_include_directories(tiklite PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${OBS_INCLUDE_DIR}"
        "${OBS_FRONTEND_INCLUDE_DIR}"
    )

    target_link_libraries(tiklite PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        "${OBS_LIB}"
        "${OBS_FRONTEND_LIB}"
        "${RUST_LIB_PATH}"
        pthread
        dl
        m
    )

    target_compile_options(tiklite PRIVATE -Wall -Wextra -fvisibility=hidden)
    target_link_options(tiklite PRIVATE -Wl,--exclude-libs,ALL)
endif()
