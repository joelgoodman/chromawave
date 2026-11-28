cmake_minimum_required(VERSION 3.20)
project(chromawave_engine C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Header-only sound engine (WP-11, ADR 002). No plugin framework, no hardware.
add_library(chromawave_engine INTERFACE)
target_include_directories(chromawave_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(chromawave_engine INTERFACE cxx_std_20)

# Vendored WAV decoder (MIT-0, see third_party/dr_wav/SOURCE.md and THIRD_PARTY_NOTICES).
add_library(chromawave_dr_wav STATIC third_party/dr_wav/dr_wav_impl.c)
target_include_directories(chromawave_dr_wav PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/dr_wav)
target_link_libraries(chromawave_engine INTERFACE chromawave_dr_wav)
# The engine consumes the core's frozen interfaces (NoteEvent, InputAdapter).
target_include_directories(chromawave_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/../core/include)

enable_testing()

add_executable(test_engine tests/test_engine.cpp)
target_link_libraries(test_engine PRIVATE chromawave_engine)
target_compile_options(test_engine PRIVATE -Wall -Wextra -Wpedantic)
add_test(NAME engine COMMAND test_engine)

add_executable(test_voices tests/test_voices.cpp)
target_link_libraries(test_voices PRIVATE chromawave_engine)
target_compile_options(test_voices PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_voices PRIVATE CAPTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../captures")
add_test(NAME voices COMMAND test_voices)

add_executable(test_preset tests/test_preset.cpp)
target_link_libraries(test_preset PRIVATE chromawave_engine)
target_compile_options(test_preset PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_preset PRIVATE DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../docs")
add_test(NAME preset COMMAND test_preset)

add_executable(test_osc tests/test_osc.cpp)
target_link_libraries(test_osc PRIVATE chromawave_engine)
target_compile_options(test_osc PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_osc PRIVATE CAPTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../captures")
add_test(NAME osc COMMAND test_osc)

add_executable(test_fallback tests/test_fallback.cpp)
target_link_libraries(test_fallback PRIVATE chromawave_engine)
target_compile_options(test_fallback PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_fallback PRIVATE
    DOCS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../docs"
    CAPTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../captures"
    PROFILES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../core/profiles")
add_test(NAME fallback COMMAND test_fallback)

add_executable(test_character tests/test_character.cpp)
target_link_libraries(test_character PRIVATE chromawave_engine)
target_compile_options(test_character PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(test_character PRIVATE CAPTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../captures")
add_test(NAME character COMMAND test_character)
