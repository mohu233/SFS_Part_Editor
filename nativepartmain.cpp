#include "nativeblueprinteditor.h"
#include "nativeparteditor.h"
#include "nativeextras.h"

#ifdef Q_OS_WIN
#include "projectassociation.h"
#endif

#include <QApplication>
#include <QIcon>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMainWindow>
#include <QMessageBox>
#include <QTabWidget>
#include <QTextStream>

#include <cstdio>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    configureNativeAppearance();
    app.setWindowIcon(QIcon(QStringLiteral(":/sfs-editor/icons/editor.ico")));
    app.setOrganizationName(QStringLiteral("SFS"));
    app.setApplicationName(QStringLiteral("SFS Texture Editor Native"));
    app.setApplicationDisplayName(QStringLiteral("SFS 零件编辑器"));
    app.setApplicationVersion(QStringLiteral(QT_STRINGIFY(SFS_EDITOR_VERSION)));

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption blueprintMode(QStringLiteral("blueprint"), QStringLiteral("在改文件工作区打开蓝图。"));
    const QCommandLineOption versionFile(QStringLiteral("version-file"), QStringLiteral("使用指定的 Version.txt。"),
                                         QStringLiteral("path"));
    parser.addOptions({blueprintMode, versionFile});
#ifdef Q_OS_WIN
    const QCommandLineOption registerProjects(QStringLiteral("register-project-files"),
                                                QStringLiteral("为当前用户注册 .sfsproj 工程文件。"));
    const QCommandLineOption unregisterProjects(QStringLiteral("unregister-project-files"),
                                                  QStringLiteral("移除当前用户的 .sfsproj 工程文件注册。"));
    parser.addOptions({registerProjects, unregisterProjects});
#endif
    parser.addPositionalArgument(QStringLiteral("project"), QStringLiteral("SFS 工程（.sfsproj 或旧版 JSON）、Blueprint.txt 或蓝图文件夹。"),
                                 QStringLiteral("[project]"));
    parser.process(app);

#ifdef Q_OS_WIN
    const bool registerRequested = parser.isSet(registerProjects);
    const bool unregisterRequested = parser.isSet(unregisterProjects);
    if (registerRequested || unregisterRequested) {
        QTextStream errors(stderr);
        if (registerRequested && unregisterRequested) {
            errors << QStringLiteral("请只指定一个工程文件注册选项。") << Qt::endl;
            return 2;
        }
        const QString executable = app.applicationFilePath();
        QString error;
        const bool ok = registerRequested ? ProjectAssociation::registerCurrentUser(executable, &error)
                                          : ProjectAssociation::unregisterCurrentUser(executable, &error);
        if (!ok)
            errors << error << Qt::endl;
        return ok ? 0 : 1;
    }
#endif

    QMainWindow window;
    auto *workspaces = new QTabWidget(&window);
    workspaces->setObjectName(QStringLiteral("editorWorkspaces"));
    workspaces->setDocumentMode(true);
    auto *partEditor = new NativePartEditor(workspaces);
    auto *blueprintEditor = new NativeBlueprintEditor(workspaces);
    workspaces->addTab(partEditor, QStringLiteral("MOD 制作"));
    workspaces->addTab(blueprintEditor, QStringLiteral("改文件"));
    window.setCentralWidget(workspaces);
    installNativeTools(&window, workspaces, partEditor, blueprintEditor);
    const auto updateWindowTitle = [&window, workspaces] {
        window.setWindowTitle(QStringLiteral("%1 %2 · %3").arg(
            QApplication::applicationDisplayName(), QApplication::applicationVersion(),
            workspaces->tabText(workspaces->currentIndex())));
    };
    QObject::connect(workspaces, &QTabWidget::currentChanged, &window, updateWindowTitle);

    const QString path = parser.positionalArguments().value(0);
    partEditor->enableDraftRecovery();
    const QFileInfo location(path);
    const bool directory = !path.isEmpty() && location.isDir();
    const bool openAsBlueprint = parser.isSet(blueprintMode) || parser.isSet(versionFile) || directory
        || location.fileName().compare(QStringLiteral("Blueprint.txt"), Qt::CaseInsensitive) == 0
        || location.fileName().compare(QStringLiteral("BlueprintPersistent.txt"), Qt::CaseInsensitive) == 0;
    if (openAsBlueprint)
        workspaces->setCurrentWidget(blueprintEditor);
    updateWindowTitle();
    window.resize(1440, 940);
    window.show();

    if (!path.isEmpty()) {
        QString error;
        bool ok;
        if (openAsBlueprint) {
            const QDir folder(path);
            const QString blueprintPath = directory ? folder.filePath(QStringLiteral("Blueprint.txt")) : path;
            ok = blueprintEditor->openBlueprint(blueprintPath, parser.value(versionFile), &error);
        } else {
            ok = partEditor->openProject(path, &error);
        }
        if (!ok)
            QMessageBox::warning(&window, QStringLiteral("打开项目失败"), error);
    }

    return app.exec();
}
