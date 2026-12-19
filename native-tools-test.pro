QT += core gui widgets testlib
CONFIG += c++17 testcase console
TEMPLATE = app
TARGET = nativetools_test
DESTDIR = $$OUT_PWD/bin
INCLUDEPATH += $$PWD
SOURCES += nativeconnections.cpp nativepartrenderer.cpp blueprintcatalog.cpp nativeblueprintdocument.cpp \
           nativepack.cpp nativepackartwork.cpp nativeextrusion.cpp modmotion.cpp nativepartproject.cpp \
           tests/nativetools_test.cpp
include(android-tools.pri)
RESOURCES += editor_artwork.qrc
