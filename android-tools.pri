SOURCES += $$PWD/adbblueprint.cpp
HEADERS += $$PWD/adbblueprint.h

exists($$PWD/third_party/android-platform-tools/adb.exe) {
    RESOURCES += $$PWD/adb_resources.qrc
}

# Only the independently built exporter is needed by either Qt application.
SFS_SOLAR_EXPORTER = $$PWD/sfs_export/bin/SFS-Solar-Pack-Exporter.exe
exists($$SFS_SOLAR_EXPORTER) {
    PRE_TARGETDEPS += $$SFS_SOLAR_EXPORTER
    !isEmpty(QMAKE_POST_LINK): QMAKE_POST_LINK += $$escape_expand(\n\t)
    QMAKE_POST_LINK += $$QMAKE_COPY $$shell_quote($$shell_path($$SFS_SOLAR_EXPORTER)) $$shell_quote($$shell_path($$DESTDIR/SFS-Solar-Pack-Exporter.exe))
}
