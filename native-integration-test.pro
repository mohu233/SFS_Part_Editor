TARGET = nativeintegration_test
include(native-app.pri)
QT += testlib
CONFIG += testcase console
# Exercise the shipping widgets while isolating the physical device boundary.
SOURCES -= nativepartmain.cpp $$PWD/adbblueprint.cpp
SOURCES += tests/nativeintegration_test.cpp
