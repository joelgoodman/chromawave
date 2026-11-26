cmake_minimum_required(VERSION 3.20)
project(roli_core CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(roli_core INTERFACE)
target_include_directories(roli_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(roli_core INTERFACE cxx_std_20)

enable_testing()

add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE roli_core)
target_compile_options(test_core PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME core COMMAND test_core)

add_executable(roli_replay tools/replay.cpp)
target_link_libraries(roli_replay PRIVATE roli_core)
target_compile_options(roli_replay PRIVATE -Wall -Wextra)
