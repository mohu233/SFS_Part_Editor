QT += core gui widgets testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = modadvanced_test
DESTDIR = $$OUT_PWD/bin
include(native-editor.pri)
include(modadvanced.pri)
SOURCES += tests/modadvanced_test.cpp nativeextrusion.cpp nativeconnections.cpp blueprintcatalog.cpp
