# Embedded Lua 5.4.9 runtime used by the Moonlight plugin host.
# See lua/LICENSE.lua.txt for the license. lua.c / luac.c are not included.
INCLUDEPATH += $$PWD/lua
SOURCES += \
    $$PWD/lua/lapi.c \
    $$PWD/lua/lauxlib.c \
    $$PWD/lua/lbaselib.c \
    $$PWD/lua/lcode.c \
    $$PWD/lua/lcorolib.c \
    $$PWD/lua/lctype.c \
    $$PWD/lua/ldblib.c \
    $$PWD/lua/ldebug.c \
    $$PWD/lua/ldo.c \
    $$PWD/lua/ldump.c \
    $$PWD/lua/lfunc.c \
    $$PWD/lua/lgc.c \
    $$PWD/lua/linit.c \
    $$PWD/lua/liolib.c \
    $$PWD/lua/llex.c \
    $$PWD/lua/lmathlib.c \
    $$PWD/lua/lmem.c \
    $$PWD/lua/loadlib.c \
    $$PWD/lua/lobject.c \
    $$PWD/lua/lopcodes.c \
    $$PWD/lua/loslib.c \
    $$PWD/lua/lparser.c \
    $$PWD/lua/lstate.c \
    $$PWD/lua/lstring.c \
    $$PWD/lua/lstrlib.c \
    $$PWD/lua/ltable.c \
    $$PWD/lua/ltablib.c \
    $$PWD/lua/ltm.c \
    $$PWD/lua/lundump.c \
    $$PWD/lua/lutf8lib.c \
    $$PWD/lua/lvm.c \
    $$PWD/lua/lzio.c
