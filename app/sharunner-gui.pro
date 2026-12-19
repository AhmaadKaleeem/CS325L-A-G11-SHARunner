# Qt project file for the desktop app. CMake builds the same target (see ../CMakeLists.txt).
# Build: qmake6 app/sharunner-gui.pro && make -j4
# The app starts the three services. Build them with CMake first and put them next to the app.
QT += widgets
TEMPLATE = app
TARGET = sharunner-gui
CONFIG += c++17
DEFINES += _GNU_SOURCE

ROOT = $$PWD/..
INCLUDEPATH += $$ROOT/app/src $$ROOT/module1-242820/src $$ROOT/module3-242835/src \
    $$ROOT/module2-242790/checker/panel $$ROOT/module2-242790/ipc/include

SOURCES += \
    $$ROOT/app/src/gui/shell/main.cpp \
    $$ROOT/app/src/gui/shell/main_window.cpp \
    $$ROOT/app/src/gui/shell/supervisor_link.cpp \
    $$ROOT/app/src/gui/shell/supervised_runner_link.cpp \
    $$ROOT/module3-242835/src/gui/shell/problem_store.cpp \
    $$ROOT/module3-242835/src/gui/shell/contest_controller.cpp \
    $$ROOT/module3-242835/src/gui/shell/contest_charts.cpp \
    $$ROOT/module3-242835/src/gui/shell/contest_panel.cpp \
    $$ROOT/module2-242790/checker/panel/panel.cpp \
    $$ROOT/module2-242790/checker/panel/files.cpp \
    $$ROOT/module2-242790/checker/panel/problem_text.cpp \
    $$ROOT/module1-242820/src/gui/runcode/frame_splitter.cpp \
    $$ROOT/module1-242820/src/gui/runcode/runner_link.cpp \
    $$ROOT/module1-242820/src/gui/runcode/run_text.cpp \
    $$ROOT/module1-242820/src/gui/runcode/run_controller.cpp \
    $$ROOT/module1-242820/src/gui/runcode/runner_client.cpp \
    $$ROOT/module1-242820/src/gui/runcode/theme.cpp \
    $$ROOT/module1-242820/src/gui/runcode/syntax_highlighter.cpp \
    $$ROOT/module1-242820/src/gui/runcode/code_editor.cpp \
    $$ROOT/module1-242820/src/gui/runcode/run_code_panel.cpp \
    $$ROOT/module2-242790/ipc/src/codec.c \
    $$ROOT/module2-242790/ipc/src/framer.c \
    $$ROOT/module2-242790/ipc/src/writer.c \
    $$ROOT/module2-242790/ipc/src/fifo.c

HEADERS += \
    $$files($$ROOT/app/src/gui/shell/*.hpp) \
    $$files($$ROOT/module3-242835/src/gui/shell/*.hpp) \
    $$files($$ROOT/module2-242790/checker/panel/*.hpp) \
    $$files($$ROOT/module1-242820/src/gui/runcode/*.hpp)
