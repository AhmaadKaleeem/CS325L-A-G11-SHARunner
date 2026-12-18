cmake_minimum_required(VERSION 3.16)
project(sharunner CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
include_directories(src)
enable_testing()

find_package(Threads REQUIRED)
add_library(runner src/runner/execute.cpp src/runner/prepare.cpp src/runner/signals.cpp
                   src/runner/resource_monitor.cpp src/runner/job_pool.cpp src/runner/jail.cpp src/runner/jail_init.cpp)
target_link_libraries(runner PUBLIC Threads::Threads)

add_executable(sharunner-runner src/runner/ipc.cpp src/runner/execution_client.cpp
                                src/runner/execution_host.cpp)
target_link_libraries(sharunner-runner runner)

add_executable(execute_test tests/runner/execute_test.cpp)
target_link_libraries(execute_test runner)
add_test(NAME execute COMMAND execute_test)
set_tests_properties(execute PROPERTIES TIMEOUT 60)

add_executable(prepare_test tests/runner/prepare_test.cpp)
target_link_libraries(prepare_test runner)
add_test(NAME prepare COMMAND prepare_test)
set_tests_properties(prepare PROPERTIES TIMEOUT 120)

add_executable(signals_test tests/runner/signals_test.cpp)
target_link_libraries(signals_test runner)
add_test(NAME signals COMMAND signals_test)
set_tests_properties(signals PROPERTIES TIMEOUT 15)

add_executable(resource_monitor_test tests/runner/resource_monitor_test.cpp)
target_link_libraries(resource_monitor_test runner)
add_test(NAME resource_monitor COMMAND resource_monitor_test)
set_tests_properties(resource_monitor PROPERTIES TIMEOUT 10)

add_test(NAME runner_ipc COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/ipc_test.py
                                        $<TARGET_FILE:sharunner-runner>)
set_tests_properties(runner_ipc PROPERTIES TIMEOUT 20)

add_test(NAME runner_slots COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/slots_test.py
                                          $<TARGET_FILE:sharunner-runner>)
set_tests_properties(runner_slots PROPERTIES TIMEOUT 45)

# Adversarial tests: hostile input and races. The slow set adds a 1100-frame burst.
add_test(NAME runner_adversarial COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/protocol_test.py)
set_tests_properties(runner_adversarial PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Isolation: hostile programs cannot signal the Runner and a fork bomb ends. The process cap protects the host
# if isolation fails.
add_test(NAME runner_isolation COMMAND bash -c "ulimit -u 1500; exec python3 \"$0\"" ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/isolation_test.py)
set_tests_properties(runner_isolation PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Verdicts: MLE for denied memory, CPU time decides TLE under load, orphaned Runner stops.
add_test(NAME runner_limits COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/limits_test.py)
set_tests_properties(runner_limits PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
add_test(NAME runner_adversarial_slow COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/protocol_test.py Backpressure)
set_tests_properties(runner_adversarial_slow PROPERTIES TIMEOUT 300 LABELS slow
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>;ADVERSARIAL_SLOW=1")
