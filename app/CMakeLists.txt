# WP-4 app shell, spike stage (ADR 003 + ADR 004 acceptance gates).
#
#   cmake -S app -B app/build -DCMAKE_BUILD_TYPE=Release      # fetches SDKs (network)
#   cmake --build app/build -j
#   ctest --test-dir app/build --output-on-failure
#
#   cmake -S app -B app/build-tests -DCHROMAWAVE_APP_TESTS_ONLY=ON   # no network: bridge tests only
#
# The app consumes core/ and engine/ read-only (SPEC §8); it never edits them.
cmake_minimum_required(VERSION 3.21)

# clap-wrapper would default to macOS 10.13. The core's JSON reader (chromawave/json.hpp,
# used by the bridge) calls std::from_chars for double, which Apple's libc++ only provides
# from macOS 26.0, so that is the floor until the core changes (a finding for WP-1).
if (NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0 CACHE STRING "Minimum macOS version")
endif()

project(chromawave_app VERSION 0.1.0 LANGUAGES C CXX)
if (APPLE)
    enable_language(OBJC OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CHROMAWAVE_APP_TESTS_ONLY "Only the network-free bridge tests (no SDK download)" OFF)

set(CW_REPO "${CMAKE_CURRENT_SOURCE_DIR}/..")

# The core and engine as include-only targets. Their own CMakeLists are not added, so their
# tests stay with tools/check.sh and are not registered twice.
add_library(cw_core INTERFACE)
target_include_directories(cw_core INTERFACE "${CW_REPO}/core/include")
add_library(cw_dr_wav STATIC "${CW_REPO}/engine/third_party/dr_wav/dr_wav_impl.c")
target_include_directories(cw_dr_wav PUBLIC "${CW_REPO}/engine/third_party/dr_wav")
set_target_properties(cw_dr_wav PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(cw_engine INTERFACE)
target_include_directories(cw_engine INTERFACE "${CW_REPO}/engine/include")
target_link_libraries(cw_engine INTERFACE cw_core cw_dr_wav)

enable_testing()

# ADR 004 gate row 6: bridge schema tests, no WebView, no network.
add_executable(test_bridge tests/test_bridge.cpp)
target_include_directories(test_bridge PRIVATE src)
target_link_libraries(test_bridge PRIVATE cw_core)
target_compile_options(test_bridge PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_bridge PRIVATE REPO_DIR="${CW_REPO}")
add_test(NAME bridge COMMAND test_bridge)

if (CHROMAWAVE_APP_TESTS_ONLY)
    return()
endif()

include(cmake/dependencies.cmake)

# --- UI assets, compiled into the binary (ADR 004 decision 4: served locally) -----------
set(CW_UI_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ui_assets.hpp")
add_custom_command(
    OUTPUT "${CW_UI_HEADER}"
    COMMAND ${CMAKE_COMMAND} -DIN="${CMAKE_CURRENT_SOURCE_DIR}/ui/index.html" -DOUT="${CW_UI_HEADER}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/index.html" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake")
add_custom_target(cw_ui_assets DEPENDS "${CW_UI_HEADER}")

# --- the editor: choc WebView behind the bridge (ADR 004) ------------------------------
add_library(cw_editor STATIC src/editor.cpp)
if (APPLE)
    target_sources(cw_editor PRIVATE src/editor_mac.mm)
    target_link_libraries(cw_editor PUBLIC "-framework WebKit" "-framework AppKit" "-framework Foundation")
endif()
add_dependencies(cw_editor cw_ui_assets)
target_include_directories(cw_editor PUBLIC src "${CHOC_ROOT}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(cw_editor PUBLIC cw_core)
set_target_properties(cw_editor PROPERTIES POSITION_INDEPENDENT_CODE ON)

# --- the CLAP plugin (ADR 003) ---------------------------------------------------------
add_library(chromawave_spike_impl STATIC src/plugin.cpp)
target_include_directories(chromawave_spike_impl PUBLIC src)
target_link_libraries(chromawave_spike_impl PUBLIC clap clap-wrapper-extensions cw_engine cw_editor)
target_compile_options(chromawave_spike_impl PRIVATE -Wall -Wextra)
set_target_properties(chromawave_spike_impl PROPERTIES POSITION_INDEPENDENT_CODE ON)

make_clapfirst_plugins(
    TARGET_NAME chromawave_spike
    IMPL_TARGET chromawave_spike_impl
    OUTPUT_NAME "Chromawave Spike"
    ENTRY_SOURCE src/entry.cpp
    BUNDLE_IDENTIFIER "org.chromawave.spike"
    BUNDLE_VERSION ${PROJECT_VERSION}
    COPY_AFTER_BUILD FALSE
    PLUGIN_FORMATS CLAP VST3 AUV2
    ASSET_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins"
    AUV2_MANUFACTURER_NAME "Chromawave"
    AUV2_MANUFACTURER_CODE "Chrw"
    AUV2_SUBTYPE_CODE "CwSp"
    AUV2_INSTRUMENT_TYPE "aumu"
    STANDALONE_CONFIGURATIONS
        standalone "Chromawave Spike" "org.chromawave.spike"
)

# --- gate harnesses (not shipped) ------------------------------------------------------
# ADR 003 row 5: a CLAP host that replays captures into the built .clap.
add_executable(clap_replay tools/clap_replay.cpp)
target_include_directories(clap_replay PRIVATE src tools)
target_link_libraries(clap_replay PRIVATE clap cw_core)
target_compile_definitions(clap_replay PRIVATE REPO_DIR="${CW_REPO}")

if (APPLE)
    # ADR 003 row 6: the same replay into the AUv2 build, through AudioToolbox.
    add_executable(au_replay tools/au_replay.cpp)
    target_include_directories(au_replay PRIVATE src tools)
    target_link_libraries(au_replay PRIVATE clap cw_core "-framework AudioToolbox" "-framework CoreFoundation")
    target_compile_definitions(au_replay PRIVATE REPO_DIR="${CW_REPO}")

    # ADR 003 row 4: plays a capture from a virtual CoreMIDI source into the standalone.
    add_executable(midi_send tools/midi_send.cpp)
    target_include_directories(midi_send PRIVATE tools)
    target_link_libraries(midi_send PRIVATE cw_core "-framework CoreMIDI" "-framework CoreFoundation")
endif()

# ADR 003 row 6: the same replay into the VST3 build, through the VST3 SDK hosting code.
set(V3 "${VST3_SDK_ROOT}")
add_executable(vst3_replay tools/vst3_replay.cpp
    "${V3}/public.sdk/source/vst/hosting/module.cpp"
    "${V3}/public.sdk/source/vst/hosting/hostclasses.cpp"
    "${V3}/public.sdk/source/vst/hosting/pluginterfacesupport.cpp"
    "${V3}/public.sdk/source/vst/hosting/processdata.cpp"
    "${V3}/public.sdk/source/vst/hosting/eventlist.cpp"
    "${V3}/public.sdk/source/vst/hosting/parameterchanges.cpp"
    "${V3}/public.sdk/source/vst/hosting/plugprovider.cpp"
    "${V3}/public.sdk/source/vst/hosting/connectionproxy.cpp"
    "${V3}/public.sdk/source/vst/utility/stringconvert.cpp"
    "${V3}/public.sdk/source/vst/vstinitiids.cpp"
    "${V3}/public.sdk/source/common/commoniids.cpp"
    "${V3}/public.sdk/source/common/memorystream.cpp"
    "${V3}/pluginterfaces/base/funknown.cpp"
    "${V3}/pluginterfaces/base/coreiids.cpp"
    "${V3}/base/source/baseiids.cpp"
    "${V3}/public.sdk/source/common/commonstringconvert.cpp"
    "${V3}/base/source/fobject.cpp"
    "${V3}/base/source/updatehandler.cpp"
    "${V3}/base/source/fstring.cpp"
    "${V3}/base/source/fdebug.cpp"
    "${V3}/base/thread/source/flock.cpp")
if (APPLE)
    target_sources(vst3_replay PRIVATE "${V3}/public.sdk/source/vst/hosting/module_mac.mm"
        "${V3}/public.sdk/source/common/threadchecker_mac.mm")
    target_link_libraries(vst3_replay PRIVATE "-framework Foundation" "-framework CoreFoundation")
    set_source_files_properties("${V3}/public.sdk/source/vst/hosting/module_mac.mm"
        PROPERTIES COMPILE_FLAGS "-fobjc-arc")
endif()
target_include_directories(vst3_replay PRIVATE src tools "${V3}")
target_compile_definitions(vst3_replay PRIVATE REPO_DIR="${CW_REPO}" RELEASE=1)
target_compile_options(vst3_replay PRIVATE -Wno-deprecated-declarations)
target_link_libraries(vst3_replay PRIVATE cw_core)

# ADR 004 row 4: replay drives the live per-note display; audio-thread timing log.
add_executable(gui_timing tools/gui_timing.cpp)
target_include_directories(gui_timing PRIVATE src tools)
target_link_libraries(gui_timing PRIVATE cw_engine cw_editor)
target_compile_definitions(gui_timing PRIVATE REPO_DIR="${CW_REPO}")
