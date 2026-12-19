cmake_minimum_required(VERSION 3.20)
project(orderbook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to an optimized build, so nobody benchmarks an -O0 binary by accident.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ORDERBOOK_SANITIZE "Build with ASan and UBSan (never for timing)" OFF)
option(ORDERBOOK_TSAN "Build with ThreadSanitizer, for the threaded pipeline" OFF)
if(ORDERBOOK_SANITIZE AND ORDERBOOK_TSAN)
    message(FATAL_ERROR "ASan and ThreadSanitizer cannot be combined")
endif()

add_compile_options(-Wall -Wextra -g)
if(ORDERBOOK_SANITIZE)
    add_compile_options(-O1 -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
elseif(ORDERBOOK_TSAN)
    add_compile_options(-O1 -fno-omit-frame-pointer -fsanitize=thread)
    add_link_options(-fsanitize=thread)
else()
    add_compile_options($<$<CONFIG:Release>:-O3> $<$<CONFIG:Release>:-march=native>)
endif()

# Compiled once and shared by the demo, tests and benchmark.
add_library(orderbook STATIC Orderbook.cpp FastOrderbook.cpp)
target_include_directories(orderbook PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(orderbook_demo main.cpp)
target_link_libraries(orderbook_demo PRIVATE orderbook)

# Checks and splits Nasdaq ITCH 5.0 daily files.
add_executable(itch_tool itch/itch_tool.cpp)

# Tests. GoogleTest is downloaded into the build directory, pinned to v1.18.0.
include(FetchContent)
FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG 063de7e9578f82b369302001269680b4b1553359
    SYSTEM)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()
include(GoogleTest)

add_executable(test_orderbook tests/test_orderbook.cpp)
target_link_libraries(test_orderbook PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_orderbook)

add_executable(test_workload tests/test_workload.cpp)
target_link_libraries(test_workload PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_workload)

add_executable(test_order_pool tests/test_order_pool.cpp)
target_link_libraries(test_order_pool PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_order_pool)

add_executable(test_fast_orderbook tests/test_fast_orderbook.cpp)
target_link_libraries(test_fast_orderbook PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_fast_orderbook)

add_executable(test_price_levels tests/test_price_levels.cpp)
target_link_libraries(test_price_levels PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_price_levels)

add_executable(test_order_id_table tests/test_order_id_table.cpp)
target_link_libraries(test_order_id_table PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_order_id_table)

add_executable(test_itch tests/test_itch.cpp)
target_link_libraries(test_itch PRIVATE orderbook GTest::gtest_main)
gtest_discover_tests(test_itch)

find_package(Threads REQUIRED)
add_executable(test_pipeline tests/test_pipeline.cpp)
target_link_libraries(test_pipeline PRIVATE orderbook GTest::gtest_main Threads::Threads)
gtest_discover_tests(test_pipeline)

# Replaces operator new to count calls, which the sanitizers also need to do.
if(NOT ORDERBOOK_SANITIZE AND NOT ORDERBOOK_TSAN)
    add_executable(test_no_allocation tests/test_no_allocation.cpp)
    target_link_libraries(test_no_allocation PRIVATE orderbook GTest::gtest_main)
    gtest_discover_tests(test_no_allocation)
endif()

# Benchmark. Google Benchmark is pinned to v1.10.0.
FetchContent_Declare(benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG f2bc56f35f4f2c9921496d19e25f558e69d1eff7
    SYSTEM)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(benchmark)

add_executable(bench_book benchmarks/bench_book.cpp)
target_link_libraries(bench_book PRIVATE orderbook benchmark::benchmark_main)

add_executable(bench_id_table benchmarks/bench_id_table.cpp)
target_link_libraries(bench_id_table PRIVATE orderbook benchmark::benchmark_main)

add_executable(bench_itch benchmarks/bench_itch.cpp)
target_link_libraries(bench_itch PRIVATE orderbook benchmark::benchmark)

# rigtorp's SPSCQueue v2.0.1, only to compare our queue with it.
FetchContent_Declare(rigtorp_spsc
    GIT_REPOSITORY https://github.com/rigtorp/SPSCQueue.git
    GIT_TAG cd49c7cb430fbb298d981c1793c0d46348c4c9d5
    SOURCE_SUBDIR none) # header only: download it, but do not run its own build
FetchContent_MakeAvailable(rigtorp_spsc)

add_executable(bench_pipeline benchmarks/bench_pipeline.cpp)
target_include_directories(bench_pipeline SYSTEM PRIVATE ${rigtorp_spsc_SOURCE_DIR}/include)
target_link_libraries(bench_pipeline PRIVATE orderbook benchmark::benchmark_main Threads::Threads)
