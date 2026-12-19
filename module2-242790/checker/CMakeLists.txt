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

if(NOT TARGET sharunner_ipc)
  add_subdirectory(../ipc ipc)
endif()
add_library(checker_engine STATIC src/engine.c)
target_include_directories(checker_engine PUBLIC src)
target_link_libraries(checker_engine PUBLIC sharunner_ipc)

find_package(Threads REQUIRED)
add_executable(sharunner-checker src/service.c src/inventory.c)
target_link_libraries(sharunner-checker PRIVATE checker_engine Threads::Threads)

# EXP-02: FIFO vs LRU test-data cache.
add_library(checker_cache STATIC ../../graphs/exp02/cache.c)
target_include_directories(checker_cache PUBLIC ../../graphs/exp02)
add_executable(exp02 ../../graphs/exp02/exp02.c)
target_link_libraries(exp02 PRIVATE checker_cache)

# Process-tree program for the Cancel and Clean Kill checks.
add_executable(proctree fixtures/proctree.c)

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME compare
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compare.py $<TARGET_FILE:sha-compare>)

  add_executable(test_engine tests/test_engine.c)
  target_link_libraries(test_engine PRIVATE checker_engine)
  add_test(NAME engine COMMAND test_engine)

  add_executable(test_cache ../../graphs/exp02/test_cache.c)
  target_link_libraries(test_cache PRIVATE checker_cache)
  add_test(NAME cache COMMAND test_cache)
  add_test(NAME exp02
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/../../graphs/exp02/test_exp02.py $<TARGET_FILE:exp02>)
  set_tests_properties(exp02 PROPERTIES TIMEOUT 600)

  add_test(NAME proctree
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_proctree.py $<TARGET_FILE:proctree>)
  set_tests_properties(proctree PROPERTIES TIMEOUT 60)

  add_test(NAME service
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_service.py
            $<TARGET_FILE:sharunner-checker> $<TARGET_FILE:sha-compare>)
  set_tests_properties(service PROPERTIES TIMEOUT 120 RESOURCE_LOCK sharunner)
endif()

add_subdirectory(panel)
