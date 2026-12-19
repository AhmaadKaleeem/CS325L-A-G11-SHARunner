cmake_minimum_required(VERSION 3.20)
project(sharunner_contest C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SHARUNNER_SANITIZE "" CACHE STRING "Sanitizers to build with, e.g. address,undefined or thread")
if(SHARUNNER_SANITIZE)
  add_compile_options(-fsanitize=${SHARUNNER_SANITIZE} -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${SHARUNNER_SANITIZE})
endif()

add_compile_definitions(_GNU_SOURCE)
add_compile_options(-Wall -Wextra -Werror)

if(NOT TARGET sharunner_ipc)
  add_subdirectory(../../module2-242790/ipc ipc)
endif()

add_library(contest_score STATIC src/score.c)
target_include_directories(contest_score PUBLIC src)

add_executable(sha-score src/sha_score.c)
target_link_libraries(sha-score PRIVATE contest_score)

find_package(Threads REQUIRED)
add_executable(sharunner-contest src/service.c)
target_link_libraries(sharunner-contest PRIVATE sharunner_ipc Threads::Threads)

include(CTest)
if(BUILD_TESTING)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)

  add_executable(test_score tests/test_score.c)
  target_compile_options(test_score PRIVATE -UNDEBUG)
  target_link_libraries(test_score PRIVATE contest_score)
  add_test(NAME score COMMAND test_score)

  add_test(NAME score_cli
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_score_cli.py $<TARGET_FILE:sha-score>)
  set_tests_properties(score_cli PROPERTIES TIMEOUT 30)

  add_test(NAME contest_service
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_service.py
            $<TARGET_FILE:sharunner-contest> $<TARGET_FILE:sha-score>)
  set_tests_properties(contest_service PROPERTIES TIMEOUT 60 RESOURCE_LOCK sharunner)
endif()
