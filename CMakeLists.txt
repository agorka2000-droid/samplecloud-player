# SampleCloud Player: the sample.cloud instrument plugin. Plays SFZ programs with sfizz.
# Native CLAP; VST3 (and AUv2 on macOS) through clap-wrapper.
#
# Targets:
#   SampleCloudPlayer-impl   static library with the whole plugin (CLAP API)
#   SampleCloudPlayer_clap   SampleCloud Player.clap
#   SampleCloudPlayer_vst3   SampleCloud Player.vst3
#   SampleCloudPlayer_standalone   the app: SampleCloud Player.exe / .app / SampleCloud Player
#   scp_test_host            renders notes through the built .clap into a WAV (ctest: scp_render)

cmake_minimum_required(VERSION 3.21)
# std::filesystem needs macOS 10.15.
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")
project(SampleCloudPlayer VERSION 0.1.5 LANGUAGES C CXX)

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

set(SCP_VERSION ${PROJECT_VERSION})
set(SCP_NAME "SampleCloud Player")
set(SCP_ID "cloud.sample.player")
set(SCP_VENDOR "sample.cloud")
set(SCP_AUTHOR "Oleg Sharonov")
set(SCP_URL "https://sample.cloud")
# Public OAuth client of the official plugin (device flow, no secret). Modified builds that sign in to
# sample.cloud should ask for a client id of their own (see TRADEMARKS.md).
set(SCP_OAUTH_CLIENT_ID "app_01M936G6Y5F4ZV20508K5Y4NCC" CACHE STRING "sample.cloud OAuth client id")
string(TIMESTAMP SCP_YEAR "%Y")

configure_file(src/plugin_info.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/plugin_info.h @ONLY)
file(READ ${SCP_SFIZZ_DIR}/LICENSE SFIZZ_LICENSE_TEXT)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/OFL.txt SCP_FONT_LICENSE_TEXT)
file(READ ${signalsmith-stretch_SOURCE_DIR}/LICENSE.txt SCP_STRETCH_LICENSE_TEXT)
file(READ ${signalsmith-linear_SOURCE_DIR}/LICENSE.txt SCP_LINEAR_LICENSE_TEXT)
configure_file(src/third_party_notices.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/third_party_notices.h @ONLY)
include(cmake/EmbedFiles.cmake)
set(SCP_FONT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts)
scp_embed_files(${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp
    FontRegular ${SCP_FONT_DIR}/IBMPlexSansCondensed-Regular.ttf
    FontMedium ${SCP_FONT_DIR}/IBMPlexSansCondensed-Medium.ttf
    FontSemiBold ${SCP_FONT_DIR}/IBMPlexSansCondensed-SemiBold.ttf)

function(scp_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /wd4100)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endfunction()

set(SCP_SOURCES
    src/cloud_session.cpp
    src/cloud_session.h
    src/editor_platform.h
    src/editor_ui.cpp
    src/editor_ui.h
    src/embedded_files.h
    ${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp
    src/editor_window.h
    src/fx_chain.cpp
    src/fx_chain.h
    src/key_map.cpp
    src/key_map.h
    src/local_scan.cpp
    src/logo_mask.cpp
    src/logo_mask.h
    src/local_scan.h
    src/note_render.cpp
    src/note_render.h
    src/params.cpp
    src/params.h
    src/player_plugin.cpp
    src/startup_args.cpp
    src/startup_args.h
    src/sample_wave.cpp
    src/sample_wave.h
    src/player_plugin.h
    src/plugin_entry.cpp
    src/plugin_entry.h
    src/plugin_state.cpp
    src/plugin_state.h
    src/settings.cpp
    src/settings.h
    src/sfz_engine.cpp
    src/sfz_engine.h
    src/sfz_import.cpp
    src/sfz_import.h
    src/sfz_sound.cpp
    src/sfz_sound.h
    src/skin.cpp
    src/skin.h
    src/theme.cpp
    src/theme.h
    src/plugin_info.h.in
    src/third_party_notices.h.in
)

if(WIN32)
    list(APPEND SCP_SOURCES
        src/win32/editor_platform_win32.cpp
        src/win32/editor_window_win32.cpp)
elseif(APPLE)
    list(APPEND SCP_SOURCES
        src/mac/editor_platform_mac.mm
        src/mac/editor_window_mac.mm)
elseif(SCP_LINUX_EDITOR)
    list(APPEND SCP_SOURCES
        src/linux/editor_platform_linux.cpp
        src/linux/editor_window_x11.cpp)
else()
    # No X11 / OpenGL development files (cmake/Dependencies.cmake): the plugin runs without a GUI.
    message(STATUS "SampleCloud Player: building without a GUI")
    list(REMOVE_ITEM SCP_SOURCES src/editor_ui.cpp src/skin.cpp ${CMAKE_CURRENT_BINARY_DIR}/generated/embedded_files.cpp)
    list(APPEND SCP_SOURCES src/editor_window_none.cpp)
endif()

add_library(SampleCloudPlayer-impl STATIC ${SCP_SOURCES})
target_include_directories(SampleCloudPlayer-impl PRIVATE src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(SampleCloudPlayer-impl
    PUBLIC clap clap-wrapper-extensions
    PRIVATE sfizz::sfizz samplecloud::samplecloud signalsmith-stretch)
if(MSVC)
    target_compile_options(SampleCloudPlayer-impl PRIVATE /bigobj) # Signalsmith's templates
endif()
if(WIN32)
    target_link_libraries(SampleCloudPlayer-impl PRIVATE scp_imgui ole32 shell32 shlwapi uuid windowscodecs)
    target_compile_definitions(SampleCloudPlayer-impl PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
elseif(APPLE)
    target_link_libraries(SampleCloudPlayer-impl PRIVATE scp_imgui "-framework Cocoa" "-framework Metal" "-framework QuartzCore" "-framework ImageIO")
    target_compile_options(SampleCloudPlayer-impl PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    # Objective-C class names are process-wide: suffix them with the version (editor_window_mac.mm).
    target_compile_definitions(SampleCloudPlayer-impl PRIVATE SCP_OBJC_SUFFIX=_${SCP_OBJC_SUFFIX})
elseif(SCP_LINUX_EDITOR)
    find_package(Threads REQUIRED)
    target_include_directories(SampleCloudPlayer-impl PRIVATE ${SCP_GLX_INCLUDE_DIR} ${stb_SOURCE_DIR})
    target_link_libraries(SampleCloudPlayer-impl PRIVATE scp_imgui X11::X11 OpenGL::GL Threads::Threads ${CMAKE_DL_LIBS})
endif()
if(NOT WIN32 AND NOT APPLE)
    set_target_properties(SampleCloudPlayer-impl PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
scp_set_warnings(SampleCloudPlayer-impl)
set_target_properties(SampleCloudPlayer-impl PROPERTIES FOLDER plugin)

set(SCP_FORMATS CLAP VST3)
if(APPLE)
    list(APPEND SCP_FORMATS AUV2)
endif()
# The standalone app: clap-wrapper's host around the same plugin, with the platform's audio and
# MIDI (WASAPI and WinMM, CoreAudio and CoreMIDI, PipeWire / JACK and the ALSA sequencer).
option(SCP_BUILD_STANDALONE "Build the standalone app" ON)
set(SCP_STANDALONE_ARGS)
if(SCP_BUILD_STANDALONE)
    set(SCP_STANDALONE_ARGS
        STANDALONE_CONFIGURATIONS standalone "${SCP_NAME}" "${SCP_ID}"
        STANDALONE_WINDOW_SIZE "1120x640"
        STANDALONE_BACKGROUND_COLOR "#0D1015"
        STANDALONE_MACOS_APP_CATEGORY "public.app-category.music"
        # the app's icon (drawn by tools/make_icon.py)
        STANDALONE_WINDOWS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon/player.ico"
        STANDALONE_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/icon/player.icns")
endif()

make_clapfirst_plugins(
    TARGET_NAME SampleCloudPlayer
    IMPL_TARGET SampleCloudPlayer-impl
    OUTPUT_NAME "${SCP_NAME}"
    ENTRY_SOURCE src/clap_entry.cpp
    BUNDLE_IDENTIFIER "${SCP_ID}"
    BUNDLE_VERSION "${SCP_VERSION}"
    COPY_AFTER_BUILD FALSE
    WINDOWS_FOLDER_VST3 TRUE # VST3 3.7 bundle layout; the Steinberg validator rejects single-file .vst3
    PLUGIN_FORMATS ${SCP_FORMATS}
    ASSET_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    AUV2_MANUFACTURER_NAME "sample.cloud"
    AUV2_MANUFACTURER_CODE "SmCl"
    AUV2_SUBTYPE_CODE "ScPl"
    AUV2_INSTRUMENT_TYPE "aumu"
    ${SCP_STANDALONE_ARGS}
)
if(APPLE AND TARGET SampleCloudPlayer_standalone)
    # clap-wrapper copies the icon in as Resources/Icon.icns but leaves CFBundleIconFile empty
    add_custom_command(TARGET SampleCloudPlayer_standalone POST_BUILD
        COMMAND plutil -replace CFBundleIconFile -string Icon "$<TARGET_FILE_DIR:SampleCloudPlayer_standalone>/../Info.plist")
endif()
foreach(t SampleCloudPlayer_clap SampleCloudPlayer_vst3 SampleCloudPlayer_auv2 SampleCloudPlayer_standalone SampleCloudPlayer_all)
    if(TARGET ${t})
        set_target_properties(${t} PROPERTIES FOLDER plugin)
    endif()
endforeach()
if(MSVC)
    set_property(DIRECTORY ${PROJECT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT scp_test_host)
endif()

# --- test host ---
option(SCP_BUILD_TESTS "Build scp_test_host and register the ctest" ON)
if(SCP_BUILD_TESTS)
    enable_testing()
    add_executable(scp_test_host tools/scp_test_host.cpp)
    target_link_libraries(scp_test_host PRIVATE clap)
    target_include_directories(scp_test_host PRIVATE src) # params.h: the parameter ids
    if(WIN32)
        target_link_libraries(scp_test_host PRIVATE shell32)
    else()
        target_link_libraries(scp_test_host PRIVATE ${CMAKE_DL_LIBS})
    endif()
    if(SCP_LINUX_EDITOR)
        # --gui on Linux: an X11 parent window and a timer / fd run loop for the editor.
        target_link_libraries(scp_test_host PRIVATE X11::X11)
        target_compile_definitions(scp_test_host PRIVATE SCP_TEST_HOST_X11)
    endif()
    scp_set_warnings(scp_test_host)
    set_target_properties(scp_test_host PROPERTIES FOLDER tools)
    add_dependencies(scp_test_host SampleCloudPlayer_clap)
    if(APPLE)
        # The .clap is a bundle: hand the host the bundle path, not the inner binary.
        set(SCP_CLAP_PATH "$<TARGET_BUNDLE_DIR:SampleCloudPlayer_clap>")
    else()
        set(SCP_CLAP_PATH "$<TARGET_FILE:SampleCloudPlayer_clap>")
    endif()
    # what the Mapping page reads from sfizz
    add_executable(scp_mapping_test tools/scp_mapping_test.cpp src/key_map.cpp src/sfz_sound.cpp src/sfz_import.cpp)
    target_include_directories(scp_mapping_test PRIVATE src)
    target_link_libraries(scp_mapping_test PRIVATE sfizz::sfizz)
    scp_set_warnings(scp_mapping_test)
    set_target_properties(scp_mapping_test PROPERTIES FOLDER tools)
    add_test(NAME scp_mapping COMMAND scp_mapping_test)
    # notes between zones: what is rendered, and the text that plays it
    add_executable(scp_notes_test tools/scp_notes_test.cpp src/note_render.cpp src/sfz_sound.cpp)
    target_include_directories(scp_notes_test PRIVATE src)
    target_link_libraries(scp_notes_test PRIVATE sfizz::sfizz signalsmith-stretch)
    target_compile_definitions(scp_notes_test PRIVATE _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(scp_notes_test PRIVATE /bigobj)
    endif()
    scp_set_warnings(scp_notes_test)
    set_target_properties(scp_notes_test PROPERTIES FOLDER tools)
    add_test(NAME scp_notes COMMAND scp_notes_test)
    add_test(NAME scp_render
        COMMAND scp_test_host "${SCP_CLAP_PATH}" --out "${CMAKE_BINARY_DIR}/scp_test_render.wav"
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    # rendered notes go to the build tree, not the user's cache
    set_tests_properties(scp_render PROPERTIES ENVIRONMENT "SCP_RENDER_CACHE=${CMAKE_BINARY_DIR}/test-rendered-notes")
endif()
