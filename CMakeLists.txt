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
set_tests_properties(runner_isolation PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Verdicts: MLE for denied memory, CPU time decides TLE under load, orphaned Runner stops.
add_test(NAME runner_limits COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/limits_test.py)
set_tests_properties(runner_limits PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Custom run: the GUI path with CUSTOM on stdin and CUSTOM_RESULT, CUSTOM_CE, LIMIT and CLEANUP on stdout.
add_test(NAME runner_custom COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/custom_test.py)
set_tests_properties(runner_custom PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Audit suites for M1 to M5 and the custom run path. Each file is one unittest module.
foreach(suite m1m2_limits m1m2_pipes m1m2_frames m3m4_signals m3m4_threads m3m4_deadline m5_slots m5_cancel custom_extra custom_events hardening)
    add_test(NAME runner_${suite} COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/${suite}_test.py)
    set_tests_properties(runner_${suite} PROPERTIES TIMEOUT 300
        ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
endforeach()
# Fault injection: disk, descriptor and process limits, bad paths, signals, clock jumps.
foreach(suite resource fs signal program)
    add_test(NAME runner_fault_${suite} COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/fault/${suite}_fault_test.py)
    set_tests_properties(runner_fault_${suite} PROPERTIES TIMEOUT 900 RUN_SERIAL TRUE
        ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
endforeach()
add_test(NAME runner_adversarial_slow COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/runner/adversarial/protocol_test.py Backpressure)
set_tests_properties(runner_adversarial_slow PROPERTIES TIMEOUT 300 LABELS slow
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>;ADVERSARIAL_SLOW=1")

# Run Code panel (M7). Needs Qt 6 Widgets. The Runner build above does not.
find_package(Qt6 QUIET COMPONENTS Widgets Test)
if(Qt6_FOUND)
    set(CMAKE_AUTOMOC ON)
    add_library(runcode STATIC
        src/gui/runcode/frame_splitter.cpp src/gui/runcode/runner_link.cpp src/gui/runcode/run_text.cpp src/gui/runcode/run_controller.cpp
        src/gui/runcode/runner_client.cpp src/gui/runcode/theme.cpp src/gui/runcode/syntax_highlighter.cpp
        src/gui/runcode/code_editor.cpp src/gui/runcode/run_code_panel.cpp)
    target_link_libraries(runcode PUBLIC Qt6::Widgets)

    add_executable(sharunner-runcode src/gui/runcode/main.cpp)
    target_link_libraries(sharunner-runcode runcode)

    add_executable(runcode_test tests/gui/runcode_test.cpp)
    target_link_libraries(runcode_test runcode Qt6::Test)
    add_test(NAME runcode COMMAND runcode_test)
    set_tests_properties(runcode PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Real Runner: round trip, compile error, time limit, cancel, and a GUI that never stalls.
    add_executable(runcode_integration_test tests/gui/runcode_integration_test.cpp)
    target_link_libraries(runcode_integration_test runcode Qt6::Test)
    add_test(NAME runcode_integration COMMAND runcode_integration_test)
    set_tests_properties(runcode_integration PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;RUNNER=$<TARGET_FILE:sharunner-runner>")

    # Extra panel tests: big output, hostile frames, stale ids, double clicks.
    add_executable(runcode_extra_test tests/gui/runcode_extra_test.cpp)
    target_link_libraries(runcode_extra_test runcode Qt6::Test)
    add_test(NAME runcode_extra COMMAND runcode_extra_test)
    set_tests_properties(runcode_extra PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;RUNNER=$<TARGET_FILE:sharunner-runner>")
else()
    message(STATUS "Qt 6 not found: the Run Code panel is not built")
endif()
