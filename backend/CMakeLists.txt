cmake_minimum_required(VERSION 3.20)
project(NanoTick VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(NANOTICK_BUILD_TESTS "Build GoogleTest unit tests" ON)
option(NANOTICK_BUILD_BENCHMARKS "Build NanoTick pipeline benchmarks" ON)
option(NANOTICK_ENABLE_MARCH_NATIVE "Enable -march=native optimization" ON)

add_library(nanotick_core STATIC
    src/logger.cpp
    src/telemetry_server.cpp
)

target_include_directories(nanotick_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

find_package(Threads REQUIRED)
target_link_libraries(nanotick_core PUBLIC Threads::Threads)

if(WIN32)
    target_link_libraries(nanotick_core PUBLIC ws2_32 winmm)
endif()

if(MSVC)
    target_compile_options(nanotick_core PUBLIC /O2 /W4 /permissive-)
else()
    target_compile_options(nanotick_core PUBLIC -O3 -Wall -Wextra)
    if(NANOTICK_ENABLE_MARCH_NATIVE)
        target_compile_options(nanotick_core PUBLIC -march=native)
    endif()
endif()

# Main Engine Executable
add_executable(nanotick_engine
    src/main.cpp
)
target_link_libraries(nanotick_engine PRIVATE nanotick_core)

# Benchmarks
if(NANOTICK_BUILD_BENCHMARKS)
    add_executable(nanotick_bench
        benchmarks/bench_pipeline.cpp
    )
    target_link_libraries(nanotick_bench PRIVATE nanotick_core)
endif()

# Unit Tests (GoogleTest via FetchContent)
if(NANOTICK_BUILD_TESTS)
    include(FetchContent)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/_deps/googletest-src/CMakeLists.txt")
        set(FETCHCONTENT_SOURCE_DIR_GOOGLETEST "${CMAKE_CURRENT_BINARY_DIR}/_deps/googletest-src" CACHE PATH "" FORCE)
    endif()
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(googletest)

    enable_testing()

    add_executable(nanotick_unit_tests
        tests/test_spsc_ring_buffer.cpp
        tests/test_order_book.cpp
        tests/test_feed_handler.cpp
        tests/test_strategy_risk.cpp
    )
    target_link_libraries(nanotick_unit_tests PRIVATE nanotick_core GTest::gtest_main)

    add_executable(nanotick_integration_tests
        tests/test_integration_pipeline.cpp
    )
    target_link_libraries(nanotick_integration_tests PRIVATE nanotick_core GTest::gtest_main)

    add_executable(nanotick_e2e_tests
        tests/test_e2e_server.cpp
    )
    target_link_libraries(nanotick_e2e_tests PRIVATE nanotick_core GTest::gtest_main)

    include(GoogleTest)
    gtest_discover_tests(nanotick_unit_tests PROPERTIES LABELS "unit")
    gtest_discover_tests(nanotick_integration_tests PROPERTIES LABELS "integration")
    gtest_discover_tests(nanotick_e2e_tests PROPERTIES LABELS "e2e")
endif()
