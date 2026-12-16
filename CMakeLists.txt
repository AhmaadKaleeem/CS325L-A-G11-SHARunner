cmake_minimum_required(VERSION 3.16)
project(sharunner CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
include_directories(src)
enable_testing()

add_library(runner src/runner/execute.cpp src/runner/prepare.cpp)

add_executable(execute_test tests/runner/execute_test.cpp)
target_link_libraries(execute_test runner)
add_test(NAME execute COMMAND execute_test)
set_tests_properties(execute PROPERTIES TIMEOUT 60)

add_executable(prepare_test tests/runner/prepare_test.cpp)
target_link_libraries(prepare_test runner)
add_test(NAME prepare COMMAND prepare_test)
set_tests_properties(prepare PROPERTIES TIMEOUT 120)
