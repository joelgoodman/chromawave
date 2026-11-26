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

add_executable(chromawave_replay tools/replay.cpp)
target_link_libraries(chromawave_replay PRIVATE chromawave_core)
target_compile_options(chromawave_replay PRIVATE -Wall -Wextra)
