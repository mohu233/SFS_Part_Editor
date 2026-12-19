QT += core gui widgets testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = nativeblueprinteditor_test
DESTDIR = $$OUT_PWD/bin

include(native-blueprint.pri)
RESOURCES += editor_artwork.qrc
SOURCES += tests/nativeblueprinteditor_test.cpp
