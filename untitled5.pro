QT += core gui widgets network
CONFIG += c++17
TARGET = SFS-Texture-Editor
VERSION = 12.11.15
DEFINES += SFS_EDITOR_VERSION=$$VERSION
DESTDIR = $$OUT_PWD/bin

!win32: error("The SFS texture editor uses Microsoft Edge WebView2 on Windows.")

SOURCES += main.cpp mainwindow.cpp editorview.cpp adbblueprint.cpp
HEADERS += mainwindow.h editorview.h adbblueprint.h
FORMS += mainwindow.ui
RESOURCES += editor_resources.qrc
exists($$PWD/third_party/android-platform-tools/adb.exe) {
    RESOURCES += adb_resources.qrc
}
DISTFILES += adb_resources.qrc

WEBVIEW2_SDK = $$PWD/third_party/webview2
INCLUDEPATH += $$WEBVIEW2_SDK
LIBS += -lole32 -luuid

QMAKE_POST_LINK += $$QMAKE_COPY $$shell_quote($$shell_path($$WEBVIEW2_SDK/WebView2Loader.dll)) $$shell_quote($$shell_path($$DESTDIR/WebView2Loader.dll))

DISTFILES += $$WEBVIEW2_SDK/LICENSE.txt $$WEBVIEW2_SDK/NOTICE.txt

SFS_SOLAR_EXPORTER = $$PWD/sfs_export/bin/SFS-Solar-Pack-Exporter.exe
exists($$SFS_SOLAR_EXPORTER) {
    PRE_TARGETDEPS += $$SFS_SOLAR_EXPORTER
    QMAKE_POST_LINK += $$escape_expand(\n\t) $$QMAKE_COPY $$shell_quote($$shell_path($$SFS_SOLAR_EXPORTER)) $$shell_quote($$shell_path($$DESTDIR/SFS-Solar-Pack-Exporter.exe))
}

DISTFILES += sfs_export/export_solar.py sfs_export/sfs_bundle.py sfs_export/SFS-Solar-Pack-Exporter.spec sfs_export/requirements.txt
DISTFILES += sfs_export/export_assembly.py sfs_export/engine_module.py sfs_export/rcs_module.py sfs_export/engine_assets.py
DISTFILES += sfs_export/native_assets/frontier-p2.bundle sfs_export/native_assets/valiant.bundle
DISTFILES += sfs_export/native_assets/rcs-plume.png sfs_export/native_assets/build_donors.py
DISTFILES += sfs_export/native_assets/build_flame_previews.py
