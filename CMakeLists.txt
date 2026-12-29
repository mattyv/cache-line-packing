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
# The message formats are compared with each other, so every writer and reader starts alike.
target_compile_options(ping_pong PRIVATE -falign-functions=64)

foreach(target linepack_codec_test linepack_columns_test linepack_tuned_test)
    add_executable(${target} ${target}.cpp)
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_compile_options(${target} PRIVATE -Wall -Wextra -UNDEBUG)
endforeach()
add_test(NAME linepack_codec_check COMMAND linepack_codec_test)
add_test(NAME linepack_columns_check COMMAND linepack_columns_test)
add_test(NAME linepack_tuned_check COMMAND linepack_tuned_test)
# The alignment check must be nothing but a check, so this one is built without asserts.
add_executable(linepack_release_test linepack_release_test.cpp)
target_compile_features(linepack_release_test PRIVATE cxx_std_20)
target_compile_options(linepack_release_test PRIVATE -Wall -Wextra -DNDEBUG)
add_test(NAME linepack_release_check COMMAND linepack_release_test)

# Each bad schema must fail to compile with its own message.
function(add_compile_failure case message)
    add_library(linepack_fail_${case} OBJECT EXCLUDE_FROM_ALL linepack_fail_test.cpp)
    target_compile_features(linepack_fail_${case} PRIVATE cxx_std_20)
    target_compile_definitions(linepack_fail_${case} PRIVATE FAIL_${case})
    add_test(NAME linepack_fail_${case}
        COMMAND ${CMAKE_COMMAND} --build ${CMAKE_BINARY_DIR} --config $<CONFIG> --target linepack_fail_${case})
    set_tests_properties(linepack_fail_${case} PROPERTIES
        PASS_REGULAR_EXPRESSION "${message}" RESOURCE_LOCK build_directory)
endfunction()
add_compile_failure(c_array "C array members are not supported: use std::array")
add_compile_failure(wide_delta "must be narrower than its field")
add_compile_failure(delta_non_integer "needs an integer field other than bool")
add_compile_failure(same_unsupported "needs an integer, bool or enum field")
add_compile_failure(upto_negative "Max cannot be negative")
add_compile_failure(upto_zero "stores nothing: use same")
foreach(case upto_in_delta upto_in_rest)
    add_compile_failure(${case} "upto<Max> limits a field's own value")
endforeach()
foreach(case too_few_columns too_many_columns tuned_too_few_columns tuned_too_many_columns
        tuned_no_columns)
    add_compile_failure(${case} "wrong number of columns")
endforeach()
add_compile_failure(bad_column "a column must be an integer type")
add_compile_failure(undeclared "declare the record's members with LINEPACK_MEMBERS")
add_compile_failure(undeclared_lossless "declare the record's members with LINEPACK_MEMBERS")
add_compile_failure(derived "declare the record's members with LINEPACK_MEMBERS")
# The compiler's own structured binding message: g++ and clang word it differently.
add_compile_failure(member_count "names? (provided|decomposes|were provided)|decomposes into")

# The reference pages under docs/ show these programs and their output. The tests keep both true.
find_package(Threads REQUIRED)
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
