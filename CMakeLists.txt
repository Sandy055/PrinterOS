cmake_minimum_required(VERSION 3.16)
project(PrinterOS VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(printeros src/main_cli.cpp)
target_include_directories(printeros PRIVATE src)
target_link_libraries(printeros PRIVATE pthread)

add_executable(printeros_tests tests/test_all.cpp)
target_include_directories(printeros_tests PRIVATE src)
target_link_libraries(printeros_tests PRIVATE pthread)
