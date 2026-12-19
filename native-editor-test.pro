QT += core gui widgets testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = nativeparteditor_test
DESTDIR = $$OUT_PWD/bin

include(native-editor.pri)
SOURCES += tests/nativeparteditor_test.cpp
