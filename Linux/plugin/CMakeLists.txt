cmake_minimum_required(VERSION 3.24)
project(lintik VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(RUST_LIB_PATH "${CMAKE_CURRENT_SOURCE_DIR}/../target/release/libtiklite_engine.a" CACHE FILEPATH "Path to Rust staticlib")

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)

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

set(LINTIK_COMMON "${CMAKE_CURRENT_SOURCE_DIR}/../../common/plugin")

add_library(tiklite MODULE
    ${LINTIK_COMMON}/lintik.hpp
    ${LINTIK_COMMON}/hub.hpp
    ${LINTIK_COMMON}/hub.cpp
    ${LINTIK_COMMON}/chat-view.hpp
    ${LINTIK_COMMON}/chat-view.cpp
    ${LINTIK_COMMON}/hud.hpp
    ${LINTIK_COMMON}/hud.cpp
    ${LINTIK_COMMON}/window.hpp
    ${LINTIK_COMMON}/window.cpp
    ${LINTIK_COMMON}/audio.cpp
    task-pool.hpp
    event-bus.hpp
    event-bus.cpp
    obs-service.hpp
    obs-service.cpp
    broadcast-dialog.hpp
    broadcast-dialog.cpp
    ${LINTIK_COMMON}/chat-dock.hpp
    ${LINTIK_COMMON}/chat-dock.cpp
    stream-settings-view.hpp
    stream-settings-view.cpp
    update-ui.hpp
    update-ui.cpp
    obs-integration.hpp
    obs-integration.cpp
    ${LINTIK_COMMON}/module-entry.cpp
    tiklite-ffi.h
)

set_target_properties(tiklite PROPERTIES
    PREFIX ""
    OUTPUT_NAME "lintik"
)

target_include_directories(tiklite PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${LINTIK_COMMON}"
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
