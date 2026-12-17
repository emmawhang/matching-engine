cmake_minimum_required(VERSION 3.20)
project(matching_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(ME_BUILD_TESTS "Build unit tests" ON)
option(ME_BUILD_BENCH "Build benchmarks" ON)
option(ME_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
option(ME_NATIVE "Optimise for the build machine (-march=native)" OFF)

# ---- warnings / instrumentation (applied to our targets only) --------------
add_library(me_options INTERFACE)
if(MSVC)
  target_compile_options(me_options INTERFACE /W4 /permissive-)
else()
  target_compile_options(me_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
                                              -Wsign-conversion)
  if(ME_SANITIZE)
    target_compile_options(me_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(me_options INTERFACE -fsanitize=address,undefined)
  endif()
  if(ME_NATIVE)
    target_compile_options(me_options INTERFACE -march=native)
  endif()
endif()

# ---- core library -----------------------------------------------------------
add_library(matching_engine
  src/order_book.cpp
  src/event_stream.cpp
)
target_include_directories(matching_engine PUBLIC include)
target_link_libraries(matching_engine PRIVATE me_options)

# ---- example apps -----------------------------------------------------------
add_executable(me_example apps/example.cpp)
target_link_libraries(me_example PRIVATE matching_engine me_options)

add_executable(me_replay apps/replay.cpp)
target_link_libraries(me_replay PRIVATE matching_engine me_options)

# ---- benchmarks ---------------------------------------------------------------
if(ME_BUILD_BENCH)
  add_executable(me_bench bench/bench_engine.cpp)
  target_link_libraries(me_bench PRIVATE matching_engine me_options)
endif()

# ---- tests ------------------------------------------------------------------
if(ME_BUILD_TESTS)
  # Prefer an installed GoogleTest (e.g. apt libgtest-dev); otherwise fetch a pinned release.
  find_package(GTest 1.14 CONFIG QUIET)
  if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(
      googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  endif()

  enable_testing()
  add_executable(me_tests
    tests/test_order_book.cpp
    tests/test_edge_cases.cpp
    tests/test_randomized.cpp
    tests/test_event_stream.cpp
  )
  target_link_libraries(me_tests PRIVATE matching_engine me_options GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(me_tests)
endif()
