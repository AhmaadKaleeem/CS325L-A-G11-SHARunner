cmake_minimum_required(VERSION 3.20)
project(sharunner_checker C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SHARUNNER_SANITIZE "" CACHE STRING "Sanitizers to build with, e.g. address,undefined or thread")
if(SHARUNNER_SANITIZE)
  add_compile_options(-fsanitize=${SHARUNNER_SANITIZE} -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${SHARUNNER_SANITIZE})
endif()

add_compile_definitions(_GNU_SOURCE)
add_compile_options(-Wall -Wextra -Werror)

add_executable(sha-compare src/sha_compare.c)

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME compare
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compare.py $<TARGET_FILE:sha-compare>)
endif()
