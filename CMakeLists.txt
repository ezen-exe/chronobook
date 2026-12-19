# Minimum CMake version & project name
cmake_minimum_required(VERSION 3.20)
project(ChronoBook LANGUAGES CXX)

# Lock the language to C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(chronobook_core INTERFACE)
target_include_directories(chronobook_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(chronobook_core INTERFACE -Wall -Wextra -Wpedantic)

enable_testing()
add_executable(test_day1 tests/test_day1.cpp)
target_link_libraries(test_day1 PRIVATE chronobook_core)
add_test(NAME Day1Tests COMMAND test_day1)
