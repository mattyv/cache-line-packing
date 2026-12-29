cmake_minimum_required(VERSION 3.24)
project(cache_line_packing LANGUAGES CXX)

# Only ping_pong and multi_update use Google Benchmark, which is downloaded.
option(LINEPACK_BENCHMARKS "Build ping_pong and multi_update" ON)
# queue_bench also needs rigtorp/SPSCQueue, so it is downloaded only when asked for.
option(LINEPACK_QUEUE_BENCHMARK "Build queue_bench" OFF)
if(LINEPACK_QUEUE_BENCHMARK AND NOT LINEPACK_BENCHMARKS)
    message(FATAL_ERROR "LINEPACK_QUEUE_BENCHMARK needs LINEPACK_BENCHMARKS=ON")
endif()
enable_testing()
find_package(Threads REQUIRED)
# Every program is left at the top of the build folder, as build/ping_pong.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_subdirectory(tests)
add_subdirectory(bench)

# The reference pages under docs/ show these programs and their output. The tests keep both true.
file(GLOB doc_examples CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/*.cpp)
foreach(source IN LISTS doc_examples)
    get_filename_component(name ${source} NAME_WE)
    add_executable(doc_${name} ${source})
    target_compile_features(doc_${name} PRIVATE cxx_std_20)
    target_compile_options(doc_${name} PRIVATE -Wall -Wextra -UNDEBUG)
    target_include_directories(doc_${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(doc_${name} PRIVATE Threads::Threads)
    add_test(NAME doc_${name} COMMAND ${CMAKE_COMMAND} -DNAME=${name} -DEXE=$<TARGET_FILE:doc_${name}>
        -DDOCS=${CMAKE_CURRENT_SOURCE_DIR}/docs -P ${CMAKE_CURRENT_SOURCE_DIR}/docs/examples/check_page.cmake)
endforeach()
