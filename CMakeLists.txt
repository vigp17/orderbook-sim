cmake_minimum_required(VERSION 3.16)
project(orderbook_sim LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(ORDERBOOK_BUILD_TESTS  "Build unit tests (GoogleTest)" ON)
option(ORDERBOOK_BUILD_BENCH  "Build benchmark harness"       ON)
option(ORDERBOOK_BUILD_PYTHON "Build pybind11 module"         OFF)

# Header-only core library.
add_library(orderbook INTERFACE)
target_include_directories(orderbook INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

include(FetchContent)

if(ORDERBOOK_BUILD_TESTS)
  FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.17.0
  )
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)

  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(t gtest gtest_main gmock gmock_main)
      if(TARGET ${t})
        target_compile_options(${t} PRIVATE -Wno-character-conversion)
      endif()
    endforeach()
  endif()

  enable_testing()
  add_executable(orderbook_tests tests/test_order_book.cpp)
  target_link_libraries(orderbook_tests PRIVATE orderbook GTest::gtest_main)
  target_compile_options(orderbook_tests PRIVATE -Wall -Wextra -Wpedantic)

  include(GoogleTest)
  gtest_discover_tests(orderbook_tests)
endif()

if(ORDERBOOK_BUILD_BENCH)
  add_executable(orderbook_bench bench/benchmark.cpp)
  target_link_libraries(orderbook_bench PRIVATE orderbook)
  target_compile_options(orderbook_bench PRIVATE -O3 -Wall -Wextra)
endif()

if(ORDERBOOK_BUILD_PYTHON)
  FetchContent_Declare(
    pybind11
    GIT_REPOSITORY https://github.com/pybind/pybind11.git
    GIT_TAG        v2.13.6
  )
  FetchContent_MakeAvailable(pybind11)

  pybind11_add_module(pyorderbook python/bindings.cpp)
  target_link_libraries(pyorderbook PRIVATE orderbook)
endif()
