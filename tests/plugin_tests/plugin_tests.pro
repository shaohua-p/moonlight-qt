TEMPLATE = app
TARGET = plugin_tests
QT += core network testlib
CONFIG += console c++17 testcase
CONFIG -= app_bundle

DEFINES += MOONLIGHT_TEST_REPO_ROOT=\\\"$$clean_path($$PWD/../..)\\\"

INCLUDEPATH += $$PWD/../../app $$PWD/../../app/plugins
SOURCES += \
    test_main.cpp \
    $$PWD/../../app/plugins/host_bridge.cpp \
    $$PWD/../../app/plugins/shortcut_rule.cpp \
    $$PWD/../../app/plugins/lua_runtime.cpp \
    $$PWD/../../app/plugins/plugin_host.cpp
HEADERS += \
    $$PWD/../../app/plugins/plugin_host.h \
    $$PWD/../../app/plugins/host_bridge.h \
    $$PWD/../../app/plugins/lua_runtime.h \
    $$PWD/../../app/plugins/shortcut_rule.h

include($$PWD/../../app/plugins/lua.pri)

win32 {
    SOURCES += $$PWD/../../app/plugins/input_hook_win.cpp
    HEADERS += $$PWD/../../app/plugins/input_hook_win.h $$PWD/../../app/plugins/scancodes_windows.h
    INCLUDEPATH += $$PWD/../../libs/windows/include/x64 $$PWD/../../libs/windows/include/x64/SDL2
    LIBS += -L$$PWD/../../libs/windows/lib/x64 -lSDL2 -luser32
}
