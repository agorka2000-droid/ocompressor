# OCompressor: a compressor with drive, EQ and a MIDI sidechain, a port of the Delphi VST2 plug-in of 2007-2013.
# Native CLAP; VST3 (and AUv2 on macOS) through clap-wrapper.
#
# Targets:
#   OCompressor-impl   static library with the whole plugin (CLAP API)
#   OCompressor_clap   OCompressor.clap
#   OCompressor_vst3   OCompressor.vst3
#   OCompressor_auv2   OCompressor.component (macOS)
#   ocomp_sound_test       the compressor against recordings of the original (ctest)
#   ocomp_test_host        runs the built .clap like a DAW would and checks it (ctest)
#
# Windows and macOS have the editor; Linux builds without one. On macOS build a universal binary with
# -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64". Packaging: packaging/windows, packaging/macos.

cmake_minimum_required(VERSION 3.21)
# std::filesystem needs macOS 10.15.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")
project(OCompressor VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The static libraries end up inside a shared plugin module.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
# Static MSVC runtime: the plugin needs no VC++ redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
if(APPLE)
    enable_language(OBJC OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 17)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

include(cmake/Dependencies.cmake)

set(OCOMP_VERSION ${PROJECT_VERSION})
set(OCOMP_NAME "OCompressor")
set(OCOMP_ID "com.olegsharonov.ocompressor")
set(OCOMP_VENDOR "Oleg Sharonov")
set(OCOMP_URL "https://sample.cloud/ocompressor")
string(TIMESTAMP OCOMP_YEAR "%Y")

configure_file(src/plugin_info.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/plugin_info.h @ONLY)
include(cmake/EmbedFiles.cmake)
set(OCOMP_FONT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts)
ocomp_embed_files(${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp
    FontRegular ${OCOMP_FONT_DIR}/IBMPlexSansCondensed-Regular.ttf
    FontMedium ${OCOMP_FONT_DIR}/IBMPlexSansCondensed-Medium.ttf
    FontSemiBold ${OCOMP_FONT_DIR}/IBMPlexSansCondensed-SemiBold.ttf)

function(ocomp_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /wd4100)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endfunction()

set(OCOMP_SOURCES
    src/analyzer.h
    src/clap_host_requests.h
    src/editor_platform.h
    src/editor_window.h
    src/comp_dsp.cpp
    src/comp_dsp.h
    src/comp_plugin.cpp
    src/comp_plugin.h
    src/factory_presets.cpp
    src/factory_presets.h
    src/params.cpp
    src/params.h
    src/plugin_entry.cpp
    src/plugin_entry.h
    src/plugin_info.h.in
    src/preset_file.cpp
    src/preset_file.h
)

if(WIN32 OR APPLE)
    list(APPEND OCOMP_SOURCES
        src/editor_ui.cpp
        src/editor_ui.h
        src/embedded_files.h
        ${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp)
endif()
if(WIN32)
    list(APPEND OCOMP_SOURCES src/win32/editor_platform_win32.cpp src/win32/editor_window_win32.cpp)
elseif(APPLE)
    list(APPEND OCOMP_SOURCES src/mac/editor_platform_mac.mm src/mac/editor_window_mac.mm)
else()
    # Linux: no editor window yet (the UI itself is portable ImGui).
    message(STATUS "OCompressor: building without a GUI on this platform")
    list(APPEND OCOMP_SOURCES src/editor_none.cpp)
endif()

add_library(OCompressor-impl STATIC ${OCOMP_SOURCES})
target_include_directories(OCompressor-impl PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(OCompressor-impl
    PUBLIC clap clap-wrapper-extensions)
if(WIN32)
    target_link_libraries(OCompressor-impl PRIVATE ocomp_imgui ole32 shell32 uuid)
    target_compile_definitions(OCompressor-impl PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(OCompressor-impl PRIVATE ocomp_imgui Threads::Threads
        "-framework Cocoa" "-framework Metal" "-framework QuartzCore")
    target_compile_options(OCompressor-impl PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    # Objective-C class names are process-wide: suffix them with the version (editor_window_mac.mm).
    target_compile_definitions(OCompressor-impl PRIVATE OCOMP_OBJC_SUFFIX=_${OCOMP_OBJC_SUFFIX})
else()
    find_package(Threads REQUIRED)
    target_link_libraries(OCompressor-impl PRIVATE Threads::Threads)
endif()
if(NOT WIN32 AND NOT APPLE)
    set_target_properties(OCompressor-impl PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
ocomp_set_warnings(OCompressor-impl)
set_target_properties(OCompressor-impl PROPERTIES FOLDER plugin)
set(OCOMP_FORMATS CLAP VST3)
if(APPLE)
    list(APPEND OCOMP_FORMATS AUV2)
endif()

make_clapfirst_plugins(
    TARGET_NAME OCompressor
    IMPL_TARGET OCompressor-impl
    OUTPUT_NAME "${OCOMP_NAME}"
    ENTRY_SOURCE src/clap_entry.cpp
    BUNDLE_IDENTIFIER "${OCOMP_ID}"
    BUNDLE_VERSION "${OCOMP_VERSION}"
    COPY_AFTER_BUILD FALSE
    WINDOWS_FOLDER_VST3 TRUE # VST3 3.7 bundle layout; the Steinberg validator rejects single-file .vst3
    PLUGIN_FORMATS ${OCOMP_FORMATS}
    ASSET_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    AUV2_MANUFACTURER_NAME "${OCOMP_VENDOR}"
    AUV2_MANUFACTURER_CODE "Olsh"
    AUV2_SUBTYPE_CODE "Ocmp"
    AUV2_INSTRUMENT_TYPE "aufx"
)
foreach(t OCompressor_clap OCompressor_vst3 OCompressor_auv2 OCompressor_all)
    if(TARGET ${t})
        set_target_properties(${t} PROPERTIES FOLDER plugin)
    endif()
endforeach()
if(MSVC)
    set_property(DIRECTORY ${PROJECT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ocomp_test_host)
endif()

# --- tests ---
option(OCOMP_BUILD_TESTS "Build the tests and register them with ctest" ON)
if(OCOMP_BUILD_TESTS)
    enable_testing()
    add_executable(ocomp_sound_test tests/sound_test.cpp tests/check.h)
    target_link_libraries(ocomp_sound_test PRIVATE OCompressor-impl)
    add_test(NAME ocomp_sound COMMAND ocomp_sound_test "${CMAKE_CURRENT_SOURCE_DIR}/tests/original")

    add_executable(ocomp_test_host tests/test_host.cpp tests/check.h)
    target_link_libraries(ocomp_test_host PRIVATE OCompressor-impl clap)
    if(NOT WIN32)
        target_link_libraries(ocomp_test_host PRIVATE ${CMAKE_DL_LIBS})
    endif()
    add_dependencies(ocomp_test_host OCompressor_clap)
    if(APPLE)
        set(OCOMP_CLAP_PATH "$<TARGET_BUNDLE_DIR:OCompressor_clap>")
    else()
        set(OCOMP_CLAP_PATH "$<TARGET_FILE:OCompressor_clap>")
    endif()
    add_test(NAME ocomp_host COMMAND ocomp_test_host "${OCOMP_CLAP_PATH}" WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

    if(WIN32) # works the editor with posted mouse messages
        add_test(NAME ocomp_editor COMMAND ocomp_test_host "${OCOMP_CLAP_PATH}" --editor WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    endif()

    foreach(t ocomp_sound_test ocomp_test_host)
        target_include_directories(${t} PRIVATE src)
        ocomp_set_warnings(${t})
        if(WIN32)
            target_compile_definitions(${t} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        endif()
        set_target_properties(${t} PROPERTIES FOLDER tests)
    endforeach()
endif()
