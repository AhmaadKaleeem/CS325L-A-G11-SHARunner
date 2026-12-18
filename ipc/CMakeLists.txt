cmake_minimum_required(VERSION 3.16)
project(sharunner_ipc C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(IPC_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)

add_library(sharunner_ipc STATIC src/codec.c src/framer.c src/writer.c src/fifo.c)
target_include_directories(sharunner_ipc PUBLIC include)
target_compile_definitions(sharunner_ipc PRIVATE _GNU_SOURCE)
target_compile_options(sharunner_ipc PRIVATE -Wall -Wextra -Werror)
if(IPC_SANITIZE)
  target_compile_options(sharunner_ipc PUBLIC -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(sharunner_ipc PUBLIC -fsanitize=address,undefined)
endif()

# Tests only when this folder is the top project, not when a service pulls the library in.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  include(CTest)
endif()
if(BUILD_TESTING AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  foreach(name codec framer writer fifo)
    add_executable(test_${name} tests/test_${name}.c)
    target_link_libraries(test_${name} PRIVATE sharunner_ipc)
    target_compile_options(test_${name} PRIVATE -Wall -Wextra -Werror)
    target_compile_definitions(test_${name} PRIVATE _GNU_SOURCE)
    add_test(NAME ${name} COMMAND test_${name})
  endforeach()

  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_executable(contract_observe tests/contract_observe.c)
  target_link_libraries(contract_observe PRIVATE sharunner_ipc)
  target_compile_options(contract_observe PRIVATE -Wall -Wextra -Werror)
  add_test(NAME contract
    COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/contract_adapter.py
            $<TARGET_FILE:contract_observe>)
endif()
