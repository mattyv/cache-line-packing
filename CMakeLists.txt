cmake_minimum_required(VERSION 3.24)
project(cache_line_packing LANGUAGES CXX)

include(FetchContent)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "")
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "")
FetchContent_Declare(benchmark
    URL https://codeload.github.com/google/benchmark/tar.gz/refs/tags/v1.9.4
    URL_HASH SHA256=b334658edd35efcf06a99d9be21e4e93e092bd5f95074c1673d5c8705d95c104)
FetchContent_MakeAvailable(benchmark)

enable_testing()
foreach(target multi_update ping_pong)
    add_executable(${target} ${target}.cpp)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE -Wall -Wextra -UNDEBUG -march=native
        $<$<CXX_COMPILER_ID:GNU>:-fno-ipa-cp>)
    target_link_libraries(${target} PRIVATE benchmark::benchmark)
    add_test(NAME ${target}_check COMMAND ${target} --check)
endforeach()

add_executable(pod_codec_test pod_codec_test.cpp)
target_compile_features(pod_codec_test PRIVATE cxx_std_20)
target_compile_options(pod_codec_test PRIVATE -Wall -Wextra -UNDEBUG)
add_test(NAME pod_codec_check COMMAND pod_codec_test)
