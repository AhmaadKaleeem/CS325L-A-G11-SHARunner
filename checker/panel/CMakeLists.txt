# Problems and Tests panel (C++17, Qt 6). Skipped where Qt is not installed.
include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
  enable_language(CXX)
  find_package(Qt6 QUIET COMPONENTS Widgets)
endif()
if(NOT Qt6_FOUND)
  message(STATUS "Qt 6 not found: the Problems and Tests panel is not built")
  return()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

add_library(problems_panel STATIC panel.cpp files.cpp problem_text.cpp)
target_include_directories(problems_panel PUBLIC .)
target_link_libraries(problems_panel PUBLIC Qt6::Widgets PRIVATE sharunner_ipc)

add_executable(sharunner-panel-demo demo.cpp)
target_link_libraries(sharunner-panel-demo PRIVATE problems_panel)

find_package(Qt6 QUIET COMPONENTS Test)
if(BUILD_TESTING AND Qt6Test_FOUND)
  add_executable(test_panel test_panel.cpp)
  target_link_libraries(test_panel PRIVATE problems_panel Qt6::Test)
  add_test(NAME panel COMMAND test_panel)
  set_tests_properties(panel PROPERTIES TIMEOUT 60 RESOURCE_LOCK sharunner ENVIRONMENT "QT_QPA_PLATFORM=offscreen;TSAN_OPTIONS=report_thread_leaks=0")  # Qt Test never joins its watchdog thread
endif()
