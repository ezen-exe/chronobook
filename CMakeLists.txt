cmake_minimum_required(VERSION 3.20)
project(ChronoBook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

add_library(chronobook_core STATIC
    src/order_book.cpp
    src/matching_engine.cpp
)
target_include_directories(chronobook_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(chronobook_core PUBLIC
    -Wall -Wextra -Wpedantic
    $<$<CONFIG:Release>:-O3 -march=native>
)
target_link_libraries(chronobook_core PUBLIC Threads::Threads)

enable_testing()

add_executable(test_day1 tests/test_day1.cpp)
target_link_libraries(test_day1 PRIVATE chronobook_core)
add_test(NAME Day1Tests COMMAND test_day1)

add_executable(test_order_book tests/test_order_book.cpp)
target_link_libraries(test_order_book PRIVATE chronobook_core)
add_test(NAME OrderBookTests COMMAND test_order_book)

add_executable(test_order_types tests/test_order_types.cpp)
target_link_libraries(test_order_types PRIVATE chronobook_core)
add_test(NAME OrderTypeTests COMMAND test_order_types)

add_executable(test_day4 tests/test_day4.cpp)
target_link_libraries(test_day4 PRIVATE chronobook_core)
add_test(NAME Day4Tests COMMAND test_day4)

add_executable(test_day5 tests/test_day5.cpp)
target_link_libraries(test_day5 PRIVATE chronobook_core)
add_test(NAME Day5Tests COMMAND test_day5)

add_executable(bench_engine benchmarks/bench_engine.cpp)
target_link_libraries(bench_engine PRIVATE chronobook_core)