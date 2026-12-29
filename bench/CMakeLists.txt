# The timing programs. linepack.h is at the top of the source folder.
include_directories(${PROJECT_SOURCE_DIR})

if(LINEPACK_BENCHMARKS)
    include(FetchContent)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "")
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "")
    FetchContent_Declare(benchmark
        URL https://codeload.github.com/google/benchmark/tar.gz/refs/tags/v1.9.4
        URL_HASH SHA256=b334658edd35efcf06a99d9be21e4e93e092bd5f95074c1673d5c8705d95c104)
    FetchContent_MakeAvailable(benchmark)
    set(timing_programs multi_update ping_pong my_record)
else()
    set(timing_programs my_record)
endif()

foreach(target IN LISTS timing_programs)
    add_executable(${target} ${target}.cpp)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE -Wall -Wextra -UNDEBUG -march=native
        $<$<CXX_COMPILER_ID:GNU>:-fno-ipa-cp>)
    if(target STREQUAL "my_record")
        target_link_libraries(${target} PRIVATE Threads::Threads)
    else()
        target_link_libraries(${target} PRIVATE benchmark::benchmark)
    endif()
    add_test(NAME ${target}_check COMMAND ${target} --check)
endforeach()
# The message formats are compared with each other, so every writer and reader starts alike.
if(LINEPACK_BENCHMARKS)
    target_compile_options(ping_pong PRIVATE -falign-functions=64)
endif()
target_compile_options(my_record PRIVATE -falign-functions=64)

if(LINEPACK_QUEUE_BENCHMARK)
    # v2.0.1 is commit cd49c7cb430fbb298d981c1793c0d46348c4c9d5. As a subproject it builds no
    # tests or examples and installs nothing.
    FetchContent_Declare(SPSCQueue
        URL https://codeload.github.com/rigtorp/SPSCQueue/tar.gz/refs/tags/v2.0.1
        URL_HASH SHA256=b2aa6bb53388f55778c704f80cb941e2208f447ad026601d189a8cb31acf5f45)
    FetchContent_MakeAvailable(SPSCQueue)
    add_executable(queue_bench queue_bench.cpp)
    target_compile_features(queue_bench PRIVATE cxx_std_20)
    # The shared headers hold functions that only the other programs use.
    target_compile_options(queue_bench PRIVATE -Wall -Wextra -Wno-unused-function -UNDEBUG -march=native
        -falign-functions=64 $<$<CXX_COMPILER_ID:GNU>:-fno-ipa-cp>)
    target_link_libraries(queue_bench PRIVATE SPSCQueue::SPSCQueue benchmark::benchmark Threads::Threads)
    add_test(NAME queue_bench_check COMMAND queue_bench --check)
endif()
