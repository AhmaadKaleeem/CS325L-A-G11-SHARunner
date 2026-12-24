# Qt project file for the desktop app. CMake builds the same target (see ../CMakeLists.txt).
# Build: qmake6 app/sharunner-gui.pro && make -j4
# The app starts the three services. Build them with CMake first and put them next to the app.
QT += widgets
TEMPLATE = app
TARGET = sharunner-gui
CONFIG += c++17
DEFINES += _GNU_SOURCE

ROOT = $$PWD/..
INCLUDEPATH += $$ROOT/app/src $$ROOT/runner/src $$ROOT/competition/src \
    $$ROOT/judging/checker/panel $$ROOT/judging/ipc/include

SOURCES += \
    $$ROOT/app/src/gui/shell/main.cpp \
    $$ROOT/app/src/gui/shell/main_window.cpp \
    $$ROOT/app/src/gui/shell/supervisor_link.cpp \
    $$ROOT/app/src/gui/shell/supervised_runner_link.cpp \
    $$ROOT/competition/src/gui/shell/problem_store.cpp \
    $$ROOT/competition/src/gui/shell/contest_controller.cpp \
    $$ROOT/competition/src/gui/shell/contest_charts.cpp \
    $$ROOT/competition/src/gui/shell/contest_panel.cpp \
    $$ROOT/judging/checker/panel/panel.cpp \
    $$ROOT/judging/checker/panel/files.cpp \
    $$ROOT/judging/checker/panel/problem_text.cpp \
    $$ROOT/runner/src/gui/runcode/frame_splitter.cpp \
    $$ROOT/runner/src/gui/runcode/runner_link.cpp \
    $$ROOT/runner/src/gui/runcode/run_text.cpp \
    $$ROOT/runner/src/gui/runcode/run_controller.cpp \
    $$ROOT/runner/src/gui/runcode/runner_client.cpp \
    $$ROOT/runner/src/gui/runcode/theme.cpp \
    $$ROOT/runner/src/gui/runcode/syntax_highlighter.cpp \
    $$ROOT/runner/src/gui/runcode/code_editor.cpp \
    $$ROOT/runner/src/gui/runcode/run_code_panel.cpp \
    $$ROOT/judging/ipc/src/codec.c \
    $$ROOT/judging/ipc/src/framer.c \
    $$ROOT/judging/ipc/src/writer.c \
    $$ROOT/judging/ipc/src/fifo.c

HEADERS += \
    $$files($$ROOT/app/src/gui/shell/*.hpp) \
    $$files($$ROOT/competition/src/gui/shell/*.hpp) \
    $$files($$ROOT/judging/checker/panel/*.hpp) \
    $$files($$ROOT/runner/src/gui/runcode/*.hpp)
