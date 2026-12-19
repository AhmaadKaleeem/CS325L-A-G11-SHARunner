cmake_minimum_required(VERSION 3.20)
project(sharunner C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra)
include_directories(app/src module1-242820/src module3-242835/src)
include(CTest)

find_package(Threads REQUIRED)
add_library(runner module1-242820/src/runner/execute.cpp module1-242820/src/runner/prepare.cpp module1-242820/src/runner/signals.cpp
                   module1-242820/src/runner/resource_monitor.cpp module1-242820/src/runner/job_pool.cpp module1-242820/src/runner/jail.cpp module1-242820/src/runner/jail_init.cpp)
target_link_libraries(runner PUBLIC Threads::Threads)

add_executable(sharunner-runner module1-242820/src/runner/ipc.cpp module1-242820/src/runner/execution_client.cpp
                                module1-242820/src/runner/execution_host.cpp)
target_link_libraries(sharunner-runner runner)

add_executable(execute_test module1-242820/tests/runner/execute_test.cpp)
target_link_libraries(execute_test runner)
add_test(NAME execute COMMAND execute_test)
set_tests_properties(execute PROPERTIES TIMEOUT 60)

add_executable(prepare_test module1-242820/tests/runner/prepare_test.cpp)
target_link_libraries(prepare_test runner)
add_test(NAME prepare COMMAND prepare_test)
set_tests_properties(prepare PROPERTIES TIMEOUT 120)

add_executable(signals_test module1-242820/tests/runner/signals_test.cpp)
target_link_libraries(signals_test runner)
add_test(NAME signals COMMAND signals_test)
set_tests_properties(signals PROPERTIES TIMEOUT 15)

add_executable(resource_monitor_test module1-242820/tests/runner/resource_monitor_test.cpp)
target_link_libraries(resource_monitor_test runner)
foreach(target execute_test prepare_test signals_test resource_monitor_test)
    target_compile_options(${target} PRIVATE -UNDEBUG)
endforeach()
add_test(NAME resource_monitor COMMAND resource_monitor_test)
set_tests_properties(resource_monitor PROPERTIES TIMEOUT 10)

add_test(NAME runner_ipc COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/ipc_test.py
                                        $<TARGET_FILE:sharunner-runner>)
set_tests_properties(runner_ipc PROPERTIES TIMEOUT 20)

add_test(NAME runner_slots COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/slots_test.py
                                          $<TARGET_FILE:sharunner-runner>)
set_tests_properties(runner_slots PROPERTIES TIMEOUT 45)

# Adversarial tests: hostile input and races. The slow set adds a 1100-frame burst.
add_test(NAME runner_adversarial COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/protocol_test.py)
set_tests_properties(runner_adversarial PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Isolation: hostile programs cannot signal the Runner and a fork bomb ends. The process cap protects the host
# if isolation fails.
add_test(NAME runner_isolation COMMAND bash -c "ulimit -u 1500; exec python3 \"$0\"" ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/isolation_test.py)
set_tests_properties(runner_isolation PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Verdicts: MLE for denied memory, CPU time decides TLE under load, orphaned Runner stops.
add_test(NAME runner_limits COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/limits_test.py)
set_tests_properties(runner_limits PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Custom run: the GUI path with CUSTOM on stdin and CUSTOM_RESULT, CUSTOM_CE, LIMIT and CLEANUP on stdout.
add_test(NAME runner_custom COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/custom_test.py)
set_tests_properties(runner_custom PROPERTIES TIMEOUT 120
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
# Audit suites for M1 to M5 and the custom run path. Each file is one unittest module.
foreach(suite m1m2_limits m1m2_pipes m1m2_frames m3m4_signals m3m4_threads m3m4_deadline m5_slots m5_cancel custom_extra custom_events hardening)
    add_test(NAME runner_${suite} COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/${suite}_test.py)
    set_tests_properties(runner_${suite} PROPERTIES TIMEOUT 300
        ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
endforeach()
# Fault injection: disk, descriptor and process limits, bad paths, signals, clock jumps.
foreach(suite resource fs signal program)
    add_test(NAME runner_fault_${suite} COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/fault/${suite}_fault_test.py)
    set_tests_properties(runner_fault_${suite} PROPERTIES TIMEOUT 900 RUN_SERIAL TRUE
        ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>")
endforeach()
add_test(NAME runner_adversarial_slow COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/module1-242820/tests/runner/adversarial/protocol_test.py Backpressure)
set_tests_properties(runner_adversarial_slow PROPERTIES TIMEOUT 300 LABELS slow
    ENVIRONMENT "RUNNER=$<TARGET_FILE:sharunner-runner>;ADVERSARIAL_SLOW=1")

add_subdirectory(module2-242790/ipc)
add_subdirectory(module2-242790/checker)
add_subdirectory(module3-242835/contest)

# The Qt supervisor locates the services beside its own executable.
set_target_properties(sharunner-checker sha-compare sharunner-contest sha-score PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME runner_checker COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/app/tests/integration/runner_checker_test.py"
        $<TARGET_FILE:sharunner-runner> $<TARGET_FILE:sharunner-checker> $<TARGET_FILE:sha-compare>)
    set_tests_properties(runner_checker PROPERTIES TIMEOUT 180 RESOURCE_LOCK sharunner)
    add_test(NAME problem_set COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/module3-242835/tests/problem_set.py" --check)
    set(full_stack_gui_arg "")
endif()

# Run Code panel (M7). Needs Qt 6 Widgets. The services above do not.
find_package(Qt6 QUIET COMPONENTS Widgets Test)
if(Qt6_FOUND)
    set(CMAKE_AUTOMOC ON)
    add_library(runcode STATIC
        module1-242820/src/gui/runcode/frame_splitter.cpp module1-242820/src/gui/runcode/runner_link.cpp module1-242820/src/gui/runcode/run_text.cpp module1-242820/src/gui/runcode/run_controller.cpp
        module1-242820/src/gui/runcode/runner_client.cpp module1-242820/src/gui/runcode/theme.cpp module1-242820/src/gui/runcode/syntax_highlighter.cpp
        module1-242820/src/gui/runcode/code_editor.cpp module1-242820/src/gui/runcode/run_code_panel.cpp)
    target_link_libraries(runcode PUBLIC Qt6::Widgets)

    add_executable(sharunner-runcode module1-242820/src/gui/runcode/main.cpp)
    target_link_libraries(sharunner-runcode runcode)

    add_executable(runcode_test module1-242820/tests/gui/runcode_test.cpp)
    target_link_libraries(runcode_test runcode Qt6::Test)
    add_test(NAME runcode COMMAND runcode_test)
    set_tests_properties(runcode PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Real Runner: round trip, compile error, time limit, cancel, and a GUI that never stalls.
    add_executable(runcode_integration_test module1-242820/tests/gui/runcode_integration_test.cpp)
    target_link_libraries(runcode_integration_test runcode Qt6::Test)
    add_test(NAME runcode_integration COMMAND runcode_integration_test)
    set_tests_properties(runcode_integration PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;RUNNER=$<TARGET_FILE:sharunner-runner>")

    # Extra panel tests: big output, hostile frames, stale ids, double clicks.
    add_executable(runcode_extra_test module1-242820/tests/gui/runcode_extra_test.cpp)
    target_link_libraries(runcode_extra_test runcode Qt6::Test)
    add_test(NAME runcode_extra COMMAND runcode_extra_test)
    set_tests_properties(runcode_extra PROPERTIES TIMEOUT 180
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;RUNNER=$<TARGET_FILE:sharunner-runner>")

    # Main window shell, supervisor, Contest & Scoreboard panel (M7, G3).
    add_library(shell_ui STATIC
        module3-242835/src/gui/shell/problem_store.cpp
        app/src/gui/shell/supervisor_link.cpp
        app/src/gui/shell/supervised_runner_link.cpp
        module3-242835/src/gui/shell/contest_controller.cpp
        module3-242835/src/gui/shell/contest_charts.cpp
        module3-242835/src/gui/shell/contest_panel.cpp
        app/src/gui/shell/main_window.cpp)
    target_link_libraries(shell_ui PUBLIC runcode problems_panel Qt6::Widgets PRIVATE sharunner_ipc)

    add_executable(sharunner-gui app/src/gui/shell/main.cpp)
    target_link_libraries(sharunner-gui shell_ui)
    set(full_stack_gui_arg $<TARGET_FILE:sharunner-gui>)

    add_executable(shell_test app/tests/shell_test.cpp)
    target_link_libraries(shell_test shell_ui Qt6::Test)
    target_compile_definitions(shell_test PRIVATE TEST_PROBLEMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/module2-242790/checker/problems")
    add_test(NAME shell COMMAND shell_test)
    set_tests_properties(shell PROPERTIES TIMEOUT 60 RESOURCE_LOCK sharunner
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
else()
    message(STATUS "Qt 6 not found: the Run Code panel is not built")
endif()

if(BUILD_TESTING)
    add_test(NAME full_stack COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/app/tests/integration/full_stack_test.py"
        $<TARGET_FILE:sharunner-runner> $<TARGET_FILE:sharunner-checker> $<TARGET_FILE:sha-compare>
        $<TARGET_FILE:sharunner-contest> $<TARGET_FILE:sha-score> ${full_stack_gui_arg})
    set_tests_properties(full_stack PROPERTIES TIMEOUT 90 RESOURCE_LOCK sharunner)
endif()
