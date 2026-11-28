cmake_minimum_required(VERSION 3.20)
project(chromawave_core CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(chromawave_core INTERFACE)
target_include_directories(chromawave_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(chromawave_core INTERFACE cxx_std_20)

enable_testing()

add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE chromawave_core)
target_compile_options(test_core PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME core COMMAND test_core)

add_executable(test_harmony tests/test_harmony.cpp)
target_link_libraries(test_harmony PRIVATE chromawave_core)
target_compile_options(test_harmony PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_harmony PRIVATE CAPTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../captures")
add_test(NAME harmony COMMAND test_harmony)

add_executable(test_json tests/test_json.cpp)
target_link_libraries(test_json PRIVATE chromawave_core)
target_compile_options(test_json PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME json COMMAND test_json)

# The app ships to older macOS than the build machine. Apple's libc++ marks some
# library functions (e.g. std::from_chars for double, macOS 26.0+) unavailable below
# their release, which is a compile error, so build and run the JSON tests again with
# an old deployment target: this fails to build if json.hpp needs a newer libc++.
if (APPLE)
    set(CHROMAWAVE_OLDEST_MACOS 11.0 CACHE STRING "Oldest macOS the core must build for")
    add_executable(test_json_oldest_macos tests/test_json.cpp)
    target_link_libraries(test_json_oldest_macos PRIVATE chromawave_core)
    target_compile_options(test_json_oldest_macos PRIVATE -Wall -Wextra -Wpedantic
        -mmacosx-version-min=${CHROMAWAVE_OLDEST_MACOS})
    target_link_options(test_json_oldest_macos PRIVATE -mmacosx-version-min=${CHROMAWAVE_OLDEST_MACOS})
    add_test(NAME json_oldest_macos COMMAND test_json_oldest_macos)
endif()

add_executable(test_profile tests/test_profile.cpp)
target_link_libraries(test_profile PRIVATE chromawave_core)
target_compile_options(test_profile PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_profile PRIVATE REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/..")
add_test(NAME profile COMMAND test_profile)

add_executable(chromawave_replay tools/replay.cpp)
target_link_libraries(chromawave_replay PRIVATE chromawave_core)
target_compile_options(chromawave_replay PRIVATE -Wall -Wextra)
# replay loads its device profiles from core/profiles/*.json (override with --profiles).
target_compile_definitions(chromawave_replay PRIVATE CHROMAWAVE_PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/profiles")
