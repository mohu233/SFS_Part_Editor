QT += core gui widgets
CONFIG += c++17
TEMPLATE = app
VERSION = 12.19.16
DEFINES += SFS_EDITOR_VERSION=$$VERSION
DESTDIR = $$OUT_PWD/bin

include(native-editor.pri)
include(native-blueprint.pri)
include(editor-icons.pri)
include(android-tools.pri)
include(modadvanced.pri)
SOURCES += nativerightpanels.cpp
HEADERS += nativerightpanels.h
SOURCES += referenceassistant.cpp referenceplacement.cpp referencescan.cpp referencesession.cpp
HEADERS += referenceassistant.h referenceplacement.h referencescan.h referencesession.h
SOURCES += nativepartmain.cpp nativeconnections.cpp nativeextras.cpp nativepack.cpp nativeextrusion.cpp nativepackartwork.cpp
HEADERS += nativeconnections.h nativeextras.h nativepack.h nativepack_p.h

win32 {
    # The .sfsproj file association in projectassociation.cpp uses icon ID 102.
    RC_ICONS += $$PWD/icons/project.ico
    DEFINES += IDI_ICON2=102
    SOURCES += projectassociation.cpp
    HEADERS += projectassociation.h
    LIBS += -lshell32 -ladvapi32
}
