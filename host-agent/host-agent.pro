TEMPLATE = app
TARGET = MoonlightHostAgent
QT += core network
CONFIG += console c++17
CONFIG -= app_bundle
DESTDIR = $$OUT_PWD

INCLUDEPATH += $$PWD/src

SOURCES += \
    src/main.cpp \
    src/agent_config.cpp \
    src/certificate.cpp \
    src/cursor_monitor.cpp \
    src/local_pipe_server.cpp \
    src/agent_server.cpp

HEADERS += \
    src/agent_config.h \
    src/certificate.h \
    src/cursor_monitor.h \
    src/local_pipe_server.h \
    src/agent_server.h

win32 {
    INCLUDEPATH += $$PWD/../libs/windows/include/x64
    LIBS += -L$$PWD/../libs/windows/lib/x64 -llibssl -llibcrypto -lws2_32 -lcrypt32 -luser32 -lgdi32
}
