#include "blueprintfiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>

#include <utility>

namespace {

constexpr qint64 maxBlueprintBytes = 24 * 1024 * 1024;
constexpr qint64 maxVersionBytes = 1024;

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool versionIsValid(const QString &version)
{
    static const QRegularExpression format(QStringLiteral("\\A[0-9]{1,4}(?:\\.[0-9]{1,4}){1,4}\\z"));
    return format.match(version).hasMatch();
}

bool readFile(const QString &path, qint64 limit, QByteArray *bytes, QString *error)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return fail(error, QStringLiteral("无法打开 %1。%2").arg(QFileInfo(path).fileName(), input.errorString()));
    if (input.size() > limit)
        return fail(error, QStringLiteral("文件过大，无法载入。"));

    *bytes = input.read(limit + 1);
    if (input.error() != QFileDevice::NoError)
        return fail(error, QStringLiteral("无法读取 %1。%2").arg(QFileInfo(path).fileName(), input.errorString()));
    if (bytes->size() > limit || !input.atEnd())
        return fail(error, QStringLiteral("文件过大，无法载入。"));
    return true;
}

QString importName(const QString &path)
{
    static const QRegularExpression suffix(QStringLiteral("\\.(txt|json)$"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression standard(QStringLiteral("\\ABlueprint(?:Persistent)?\\z"),
                                             QRegularExpression::CaseInsensitiveOption);
    QString name = QFileInfo(path).fileName();
    name.remove(suffix);
    return standard.match(name).hasMatch() ? QStringLiteral("导入的火箭") : name;
}

QString directoryName(QString name)
{
    static const QRegularExpression invalid(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]"));
    static const QRegularExpression trailing(QStringLiteral("[. ]+\\z"));
    static const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    name = name.left(100).trimmed();
    name.replace(invalid, QStringLiteral("_"));
    name.remove(trailing);
    if (name.isEmpty())
        name = QStringLiteral("火箭蓝图");
    if (reserved.match(name).hasMatch())
        name.prepend(QLatin1Char('_'));
    return name;
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool occupied(const QString &path)
{
    const QFileInfo entry(path);
    return entry.exists() || entry.isSymLink();
}

} // namespace

QString BlueprintFiles::defaultVersion()
{
    return QStringLiteral("1.7.00.0");
}

bool BlueprintFiles::selectPaths(const QStringList &files, QString *blueprintPath, QString *versionPath, QString *error)
{
    if (error)
        error->clear();
    QString blueprint, version;
    for (const QString &path : files) {
        const auto name = QFileInfo(path).fileName();
        QString &target = name.compare(QStringLiteral("Version.txt"), Qt::CaseInsensitive) == 0
            ? version : blueprint;
        if (!target.isEmpty())
            return fail(error, QStringLiteral("请选择一份蓝图和至多一份 Version.txt。"));
        target = path;
    }
    if (blueprint.isEmpty())
        return fail(error, QStringLiteral("请选择一份 Blueprint.txt，可同时选择 Version.txt。"));
    *blueprintPath = blueprint;
    *versionPath = version;
    return true;
}

bool BlueprintFiles::read(const QString &blueprintPath, const QString &versionPath, Input *input, QString *error)
{
    if (error)
        error->clear();

    Input result;
    if (!readFile(blueprintPath, maxBlueprintBytes, &result.blueprint, error))
        return false;
    result.name = importName(blueprintPath);
    result.version = defaultVersion();

    QString resolvedVersion = versionPath;
    if (resolvedVersion.isEmpty()) {
        const QString sibling = QFileInfo(blueprintPath).dir().filePath(QStringLiteral("Version.txt"));
        if (occupied(sibling))
            resolvedVersion = sibling;
    }
    if (!resolvedVersion.isEmpty()) {
        QByteArray bytes;
        if (!readFile(resolvedVersion, maxVersionBytes, &bytes, error))
            return false;
        if (bytes.startsWith("\xef\xbb\xbf"))
            bytes.remove(0, 3);
        QString version = QString::fromUtf8(bytes).trimmed();
        if (version.size() >= 2 && version.startsWith(QLatin1Char('"')) && version.endsWith(QLatin1Char('"')))
            version = version.mid(1, version.size() - 2);
        if (!versionIsValid(version))
            return fail(error, QStringLiteral("Version.txt 里的游戏版本号无效。"));
        result.version = version;
    }

    *input = std::move(result);
    return true;
}

bool BlueprintFiles::validateExport(const QString &version, const QByteArray &blueprint, QString *error)
{
    if (error)
        error->clear();
    if (blueprint.isEmpty() || blueprint.size() > maxBlueprintBytes
        || !QJsonDocument::fromJson(blueprint).object().value(QStringLiteral("parts")).isArray()) {
        return fail(error, QStringLiteral("无法导出此蓝图。Blueprint.txt 必须包含零件数组，并小于 24 MB。"));
    }
    if (!versionIsValid(version))
        return fail(error, QStringLiteral("无法导出此蓝图。游戏版本号无效。"));
    return true;
}

bool BlueprintFiles::write(const QString &parentFolder, const QString &name, const QString &version,
                           const QByteArray &blueprint, QString *resultDir, QString *error)
{
    if (resultDir)
        resultDir->clear();
    if (!validateExport(version, blueprint, error))
        return false;
    if (parentFolder.isEmpty() || !QFileInfo(parentFolder).isDir())
        return fail(error, QStringLiteral("无法创建蓝图文件夹。请选择可写的目录。"));

    QDir parent(QFileInfo(parentFolder).absoluteFilePath());
    const QString base = directoryName(name);
    QTemporaryDir staged(parent.filePath(QStringLiteral(".sfs-blueprint-XXXXXX")));
    const QByteArray versionText = '"' + version.toLatin1() + "\"\n";
    if (!staged.isValid() || !writeFile(staged.filePath(QStringLiteral("Blueprint.txt")), blueprint)
        || !writeFile(staged.filePath(QStringLiteral("Version.txt")), versionText)) {
        return fail(error, QStringLiteral("无法写入蓝图文件。"));
    }

    const QString temporary = QFileInfo(staged.path()).fileName();
    for (int count = 1; count <= 100; ++count) {
        const QString destination = count == 1 ? base : base + QStringLiteral(" (%1)").arg(count);
        const QString absolute = parent.filePath(destination);
        if (occupied(absolute))
            continue;
        if (parent.rename(temporary, destination)) {
            staged.setAutoRemove(false);
            if (resultDir)
                *resultDir = absolute;
            return true;
        }
        if (!occupied(absolute))
            break;
    }
    return fail(error, QStringLiteral("无法创建蓝图文件夹。请选择可写的目录。"));
}
