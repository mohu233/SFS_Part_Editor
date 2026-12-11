#include "mainwindow.h"

#include <QApplication>
#include <QMessageBox>
#include <objbase.h>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("SFS"));
    app.setApplicationName(QStringLiteral("SFS Texture Editor"));
    app.setApplicationVersion(QStringLiteral(QT_STRINGIFY(SFS_EDITOR_VERSION)));

    const HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(result)) {
        QMessageBox::critical(nullptr, QObject::tr("SFS 零件编辑器"),
            QObject::tr("无法初始化 Windows WebView2 所需的 COM 环境。"));
        return 1;
    }

    int exitCode;
    {
        MainWindow window;
        window.show();
        exitCode = app.exec();
    }
    CoUninitialize();
    return exitCode;
}
