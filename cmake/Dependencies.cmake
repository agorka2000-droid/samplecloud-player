# Third-party code of SampleCloud Player.
#
#   sfizz         our fork (BSD-2-Clause), git submodule external/sfizz; static target sfizz::sfizz
#   clap-wrapper  free-audio/clap-wrapper (MIT), fetched at configure time; it downloads the CLAP SDK
#                 (MIT) and the VST3 SDK (MIT since 3.8) into the build tree
#   Dear ImGui    ocornut/imgui (MIT), fetched at configure time; target scp_imgui with this OS' backends
#   samplecloud   samplecloud-cpp (MIT), the sample.cloud API client, fetched at configure time; it
#                 fetches nlohmann/json (MIT) and uses libcurl on macOS and Linux
#   stb           nothings/stb (public domain / MIT), Linux only: stb_image decodes the covers
#   Signalsmith   Signalsmith Stretch and Signalsmith Linear (MIT, header-only), fetched at configure
#                 time: they render the notes between zones (src/note_render.cpp)
#
# Offline builds: FETCHCONTENT_SOURCE_DIR_CLAP-WRAPPER / FETCHCONTENT_SOURCE_DIR_IMGUI /
# FETCHCONTENT_SOURCE_DIR_SAMPLECLOUD / FETCHCONTENT_SOURCE_DIR_SIGNALSMITH-STRETCH /
# FETCHCONTENT_SOURCE_DIR_SIGNALSMITH-LINEAR, CLAP_SDK_ROOT and
# VST3_SDK_ROOT pointing at local checkouts, and CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES=OFF.

include_guard(GLOBAL)
include(FetchContent)

# --- sfizz ---
set(SCP_SFIZZ_DIR "${PROJECT_SOURCE_DIR}/external/sfizz" CACHE PATH "sfizz source tree (the fork)")
if(NOT EXISTS "${SCP_SFIZZ_DIR}/src/sfizz.hpp")
    message(FATAL_ERROR "sfizz not found at ${SCP_SFIZZ_DIR}. Run: git submodule update --init --recursive")
endif()
set(SFIZZ_JACK OFF CACHE BOOL "" FORCE)
set(SFIZZ_RENDER OFF CACHE BOOL "" FORCE)
set(SFIZZ_SHARED OFF CACHE BOOL "" FORCE)
set(SFIZZ_TESTS OFF CACHE BOOL "" FORCE)
set(SFIZZ_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(SFIZZ_DEMOS OFF CACHE BOOL "" FORCE)
set(SFIZZ_DEVTOOLS OFF CACHE BOOL "" FORCE)
set(SFIZZ_USE_SNDFILE OFF CACHE BOOL "" FORCE)
set(SFIZZ_GIT_SUBMODULE_CHECK OFF CACHE BOOL "" FORCE)
set(ABSL_PROPAGATE_CXX_STD ON CACHE BOOL "" FORCE)
# WavPack's MASM decoder: plain C is fast enough here, and the MSBuild MASM customization is not
# available on every Visual Studio install.
set(WAVPACK_ENABLE_ASM OFF CACHE BOOL "" FORCE)
add_subdirectory("${SCP_SFIZZ_DIR}" "${CMAKE_BINARY_DIR}/external/sfizz" EXCLUDE_FROM_ALL)

function(scp_set_folder_recursive dir folder)
    get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t ${targets})
        get_target_property(type ${t} TYPE)
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            set_target_properties(${t} PROPERTIES FOLDER "${folder}")
        endif()
    endforeach()
    get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(s ${subdirs})
        scp_set_folder_recursive("${s}" "${folder}")
    endforeach()
endfunction()
scp_set_folder_recursive("${SCP_SFIZZ_DIR}" "external/sfizz")

# --- clap-wrapper (+ CLAP SDK, VST3 SDK) ---
set(CLAP_WRAPPER_DOWNLOAD_DEPENDENCIES ON CACHE BOOL "Download CLAP / VST3 SDKs at configure time")
set(CLAP_WRAPPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CLAP_WRAPPER_CXX_STANDARD 17)
FetchContent_Declare(clap-wrapper
    GIT_REPOSITORY https://github.com/free-audio/clap-wrapper.git
    GIT_TAG v0.18.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(clap-wrapper)

# --- Signalsmith Stretch + Signalsmith Linear (MIT, header-only): notes between zones ---
FetchContent_Declare(signalsmith-linear
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
    GIT_TAG 0.6.6
    GIT_SHALLOW TRUE)
FetchContent_Declare(signalsmith-stretch
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG 88061fd4eda56a2353c5d65c74aa3f4ccf76f9da)
FetchContent_MakeAvailable(signalsmith-linear signalsmith-stretch)

# --- samplecloud-cpp (+ nlohmann/json) ---
FetchContent_Declare(samplecloud
    GIT_REPOSITORY https://github.com/agorka2000-droid/samplecloud-cpp.git
    GIT_TAG 5c0ef5d033aaae11821ce465bdf32397b580636d)
FetchContent_MakeAvailable(samplecloud)
foreach(t samplecloud nlohmann_json)
    if(TARGET ${t})
        get_target_property(type ${t} TYPE)
        if(NOT type STREQUAL "INTERFACE_LIBRARY")
            set_target_properties(${t} PROPERTIES FOLDER external)
        endif()
    endif()
endforeach()

# --- Dear ImGui ---
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(imgui)

add_library(scp_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp)
target_include_directories(scp_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_features(scp_imgui PUBLIC cxx_std_17)
set_target_properties(scp_imgui PROPERTIES FOLDER external)
if(WIN32)
    target_sources(scp_imgui PRIVATE
        ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
    target_link_libraries(scp_imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)
elseif(APPLE)
    # Metal renderer only: the editor's own NSView feeds the input (src/mac/editor_window_mac.mm).
    # imgui_impl_osx is left out because its app-wide event monitor is not safe inside a plugin host.
    set(_scp_metal ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm)
    target_sources(scp_imgui PRIVATE ${_scp_metal})
    # Objective-C class names are process-wide: give the backend's classes our own names, so that
    # another plugin with its own (other) copy of Dear ImGui in the same host cannot collide with them.
    string(REPLACE "." "_" SCP_OBJC_SUFFIX "${PROJECT_VERSION}")
    set_source_files_properties(${_scp_metal} PROPERTIES COMPILE_DEFINITIONS
        "MetalBuffer=SCP_MetalBuffer_${SCP_OBJC_SUFFIX};FramebufferDescriptor=SCP_FramebufferDescriptor_${SCP_OBJC_SUFFIX};MetalContext=SCP_MetalContext_${SCP_OBJC_SUFFIX}")
    target_compile_options(scp_imgui PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(scp_imgui PUBLIC "-framework Metal" "-framework QuartzCore" "-framework Foundation")
else()
    # Linux: OpenGL 3 renderer only (its own GL loader, no GLEW); the editor's X11 window feeds the
    # input (src/linux/editor_window_x11.cpp). Without the X11 / OpenGL development files the plugin
    # builds without an editor (SCP_LINUX_EDITOR OFF).
    find_package(X11)
    set(OpenGL_GL_PREFERENCE LEGACY) # libGL: GL and GLX in one library
    find_package(OpenGL)
    find_path(SCP_GLX_INCLUDE_DIR GL/glx.h HINTS ${OPENGL_INCLUDE_DIR})
    if(X11_FOUND AND TARGET OpenGL::GL AND SCP_GLX_INCLUDE_DIR)
        set(SCP_LINUX_EDITOR ON)
        target_sources(scp_imgui PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
        target_link_libraries(scp_imgui PUBLIC ${CMAKE_DL_LIBS})
        # stb_image (public domain / MIT): decodes the program covers (JPEG, PNG); Windows and macOS
        # use the OS decoders.
        FetchContent_Declare(stb
            GIT_REPOSITORY https://github.com/nothings/stb.git
            GIT_TAG 1da9ade1e66195252114f5da497f244704a6c58d)
        FetchContent_MakeAvailable(stb)
    else()
        set(SCP_LINUX_EDITOR OFF)
        message(WARNING "SampleCloud Player: X11 or OpenGL (GLX) development files not found - building without the editor. "
                        "Debian/Ubuntu: sudo apt install libx11-dev libgl-dev")
    endif()
    # Only clap_entry / GetPluginFactory leave the module: another plugin's Dear ImGui (or GL loader)
    # in the same host must not bind to ours.
    set_target_properties(scp_imgui PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
