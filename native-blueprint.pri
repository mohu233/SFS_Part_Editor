INCLUDEPATH += $$PWD
QT += network
SOURCES += $$PWD/blueprintartwork.cpp $$PWD/blueprintskin.cpp
HEADERS += $$PWD/blueprintartwork.h $$PWD/blueprintskin.h
!contains(SOURCES, .*nativepartrenderer\.cpp) {
    SOURCES += $$PWD/nativepartrenderer.cpp
    HEADERS += $$PWD/nativepartrenderer.h
}
SOURCES += $$PWD/nativeblueprinteditor.cpp $$PWD/nativeblueprintdocument.cpp \
           $$PWD/blueprintfiles.cpp $$PWD/blueprintcatalog.cpp $$PWD/blueprintinterstages.cpp
HEADERS += $$PWD/nativeblueprinteditor.h $$PWD/nativeblueprintdocument.h \
           $$PWD/blueprintfiles.h $$PWD/blueprintcatalog.h $$PWD/blueprintinterstages.h
