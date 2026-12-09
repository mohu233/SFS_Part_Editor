#include "adbblueprint.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>

#include <array>
#include <memory>
#include <optional>
#include <utility>

#ifdef Q_OS_WIN
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

namespace {

constexpr qsizetype maxBlueprintBytes = 24 * 1024 * 1024;
constexpr int commandTimeout = 12000;
constexpr int transferTimeout = 90000;
constexpr int installBudget = 108000;
constexpr int packInstallBudget = transferTimeout * 2 + commandTimeout * 3;
constexpr int cleanupBudget = 2400;
const QString sfsPackage = QStringLiteral("com.StefMorojna.SpaceflightSimulator");
const QString blueprintFile = QStringLiteral("Blueprint.txt");
const QString versionFile = QStringLiteral("Version.txt");
const QString stagedPackFile = QStringLiteral("payload.tmp");

QString tr(const char *text)
{
    return QCoreApplication::translate("AdbBlueprint", text);
}

QJsonObject failure(const QString &message)
{
    return {{QStringLiteral("ok"), false}, {QStringLiteral("message"), message}};
}

// The only program launched is the content-verified application resource, even when a system ADB exists.
QString adbExecutable(QString &error)
{
    struct Asset { QString name; QByteArray bytes; QByteArray digest; };
    std::array<Asset, 4> assets{{
        {QStringLiteral("adb.exe"), {}, {}}, {QStringLiteral("AdbWinApi.dll"), {}, {}},
        {QStringLiteral("AdbWinUsbApi.dll"), {}, {}}, {QStringLiteral("libwinpthread-1.dll"), {}, {}}
    }};
    QCryptographicHash version(QCryptographicHash::Sha256);
    for (auto &asset : assets) {
        QFile resource(QStringLiteral(":/sfs-adb/") + asset.name);
        if (resource.open(QIODevice::ReadOnly))
            asset.bytes = resource.readAll();
        if (asset.bytes.isEmpty()) {
            error = tr("应用内置的 ADB 文件缺失：%1。请重新安装编辑器。").arg(asset.name);
            return {};
        }
        asset.digest = QCryptographicHash::hash(asset.bytes, QCryptographicHash::Sha256);
        version.addData(asset.digest);
    }

    const auto cache = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (cache.isEmpty()) {
        error = tr("无法定位应用的 ADB 缓存目录。");
        return {};
    }
    const QString path = QDir(cache).filePath(QStringLiteral("sfs-adb/") + QString::fromLatin1(version.result().toHex()));
    if (!QDir().mkpath(path) || QFileInfo(path).isSymLink()) {
        error = tr("无法创建应用的 ADB 缓存目录。");
        return {};
    }
    const QDir directory(path);
    QLockFile lock(directory.filePath(QStringLiteral("extract.lock")));
    if (!lock.tryLock(5000)) {
        error = tr("ADB 文件正在准备，请稍后重试。");
        return {};
    }
    const auto matches = [](const QString &fileName, const Asset &asset) {
        const QFileInfo info(fileName);
        QFile file(fileName);
        if (!info.isFile() || info.isSymLink() || info.size() != asset.bytes.size() || !file.open(QIODevice::ReadOnly))
            return false;
        QCryptographicHash verifier(QCryptographicHash::Sha256);
        return verifier.addData(&file) && verifier.result() == asset.digest;
    };
    for (const auto &asset : assets) {
        const QString destination = directory.filePath(asset.name);
        if (matches(destination, asset))
            continue;
        QSaveFile file(destination);
        if (QFileInfo(destination).isSymLink() || !file.open(QIODevice::WriteOnly)
            || file.write(asset.bytes) != asset.bytes.size() || !file.commit() || !matches(destination, asset)) {
            error = tr("无法写入或验证内置 ADB 文件：%1。").arg(asset.name);
            return {};
        }
    }
    return directory.filePath(QStringLiteral("adb.exe"));
}

QProcessEnvironment adbEnvironment(const QString &directory)
{
    QProcessEnvironment environment;
    // Preserve OS/user locations (including the user's existing ADB key) without loading PATH or ADB overrides.
    for (const char *key : {"SystemRoot", "WINDIR", "SystemDrive", "ComSpec", "ProgramData", "USERPROFILE",
                           "LOCALAPPDATA", "APPDATA", "HOME", "HOMEDRIVE", "HOMEPATH", "TEMP", "TMP"}) {
        const auto value = qEnvironmentVariable(key);
        if (!value.isEmpty())
            environment.insert(QString::fromLatin1(key), value);
    }
    const QString system32 = QDir(environment.value(QStringLiteral("SystemRoot"))).filePath(QStringLiteral("System32"));
    environment.insert(QStringLiteral("PATH"), QDir::toNativeSeparators(directory)
                       + QDir::listSeparator() + QDir::toNativeSeparators(system32));
    return environment;
}

struct CommandResult {
    QByteArray output;
    QByteArray error;
    QString processError;
    bool ok = false;
};

CommandResult runAdb(const QString &program, const QStringList &arguments, int timeout = commandTimeout)
{
    const QString timeoutMessage = tr("ADB 响应超时。请检查设备连接和游戏中的安装结果，再重试。");
    if (timeout <= 0)
        return {{}, {}, timeoutMessage, false};
    const QDeadlineTimer deadline(timeout);
    QProcess process;
    const QString directory = QFileInfo(program).absolutePath();
    process.setProgram(program);
    process.setWorkingDirectory(directory);
    process.setArguments(arguments);
    process.setProcessEnvironment(adbEnvironment(directory));
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    process.start();
    if (!process.waitForStarted(static_cast<int>(qMin<qint64>(5000, deadline.remainingTime())))) {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(400);
        }
        return {{}, {}, deadline.hasExpired() ? timeoutMessage
                                             : tr("无法启动内置 ADB：%1").arg(process.errorString()), false};
    }
    if (!process.waitForFinished(static_cast<int>(deadline.remainingTime()))) {
        process.kill();
        process.waitForFinished(400);
        return {{}, process.readAllStandardError(), timeoutMessage, false};
    }
    return {process.readAllStandardOutput(), process.readAllStandardError(), {},
            process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0};
}

QString adbError(const CommandResult &result, const QString &fallback)
{
    if (!result.processError.isEmpty())
        return result.processError;
    const QString detail = QString::fromUtf8(result.error).simplified().left(350);
    if (detail.contains(QStringLiteral("unauthorized"), Qt::CaseInsensitive))
        return tr("设备尚未授权 ADB。请解锁设备并接受 USB 调试授权。");
    if (detail.contains(QStringLiteral("offline"), Qt::CaseInsensitive)
        || detail.contains(QStringLiteral("device not found"), Qt::CaseInsensitive)
        || (detail.contains(QStringLiteral("device '")) && detail.contains(QStringLiteral("not found"))))
        return tr("所选设备已离线或断开。请重新连接并刷新设备列表。");
    return detail.isEmpty() ? fallback : fallback + QLatin1Char('\n') + detail;
}

bool validSerial(const QString &serial)
{
    static const QRegularExpression format(QStringLiteral("^[A-Za-z0-9_.:%\\[\\]-]{1,255}$"));
    return !serial.startsWith(QLatin1Char('-')) && format.match(serial).hasMatch();
}

QString transport(const QString &serial, const QMap<QString, QString> &attributes)
{
    if (serial.startsWith(QStringLiteral("emulator-")) || serial.startsWith(QStringLiteral("127.0.0.1:"))
        || serial.startsWith(QStringLiteral("localhost:")) || serial.startsWith(QStringLiteral("[::1]:")))
        return QStringLiteral("emulator");
    if (serial.contains(QLatin1Char(':')) || serial.contains(QStringLiteral("._adb-tls-connect.")))
        return QStringLiteral("network");
    return attributes.contains(QStringLiteral("usb")) ? QStringLiteral("usb") : QString();
}

QJsonArray connectedDevices(const QString &program, QString &error, int timeout = commandTimeout)
{
    const auto response = runAdb(program, {QStringLiteral("devices"), QStringLiteral("-l")}, timeout);
    if (!response.ok) {
        error = adbError(response, tr("无法读取 ADB 设备列表。"));
        return {};
    }
    static const QRegularExpression row(QStringLiteral("^(\\S+)\\s+(no permissions|\\S+)(?:\\s+(.*))?$"));
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    const auto lines = QString::fromUtf8(response.output).split(QLatin1Char('\n'));
    bool header = false;
    QJsonArray result;
    for (const auto &line : lines) {
        const auto stripped = line.trimmed();
        if (stripped == QStringLiteral("List of devices attached")) {
            header = true;
            continue;
        }
        if (!header)
            continue;
        const auto match = row.match(stripped);
        if (!match.hasMatch() || !validSerial(match.captured(1)))
            continue;
        const QString serial = match.captured(1);
        QMap<QString, QString> attributes;
        for (const auto &word : match.captured(3).split(whitespace, Qt::SkipEmptyParts)) {
            const auto separator = word.indexOf(QLatin1Char(':'));
            if (separator > 0)
                attributes.insert(word.left(separator), word.mid(separator + 1));
        }
        result.append(QJsonObject{
            {QStringLiteral("serial"), serial}, {QStringLiteral("state"), match.captured(2)},
            {QStringLiteral("model"), attributes.value(QStringLiteral("model"))},
            {QStringLiteral("product"), attributes.value(QStringLiteral("product"))},
            {QStringLiteral("device"), attributes.value(QStringLiteral("device"))},
            {QStringLiteral("transportId"), attributes.value(QStringLiteral("transport_id"))},
            {QStringLiteral("transport"), transport(serial, attributes)}
        });
    }
    if (!header)
        error = tr("内置 ADB 没有返回有效的设备列表。");
    return result;
}

QString quote(QString text)
{
    text.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + text + QLatin1Char('\'');
}

class SelectedDevice {
public:
    SelectedDevice(QString program, QString serial, QDeadlineTimer deadline)
        : program(std::move(program)), serial(std::move(serial)), deadline(deadline) {}

    CommandResult run(const QStringList &arguments, int timeout = commandTimeout) const
    {
        return runAdb(program, QStringList{QStringLiteral("-s"), serial} + arguments,
                      static_cast<int>(qMin<qint64>(timeout, deadline.remainingTime())));
    }

    CommandResult shell(const QString &command) const
    {
        return run({QStringLiteral("shell"), command});
    }

    void cleanup(const QString &command) const
    {
        runAdb(program, {QStringLiteral("-s"), serial, QStringLiteral("shell"), command}, cleanupBudget);
    }

    QString program;
    QString serial;

private:
    QDeadlineTimer deadline;
};

struct RemoteStaging {
    const SelectedDevice &device;
    QStringList files;
    QString path;

    ~RemoteStaging()
    {
        if (!path.isEmpty()) {
            // Remove only the files allocated for this attempt, then the temporary directory if empty.
            QStringList targets;
            for (const auto &file : files)
                targets.append(quote(path + QLatin1Char('/') + file));
            device.cleanup(QStringLiteral("rm -f %1; rmdir %2").arg(targets.join(QLatin1Char(' ')), quote(path)));
        }
    }
};

struct BlueprintFiles {
    QString name;
    QByteArray blueprint;
    QByteArray version;
};

QString safeInstallName(QString name, const QString &fallback)
{
    static const QRegularExpression badName(QStringLiteral("[\\\\/:*?\"<>|\\p{Cc}]"));
    static const QRegularExpression lastDotOrSpace(QStringLiteral("[. ]+$"));
    name = name.left(150).trimmed();
    name.replace(badName, QStringLiteral("_"));
    while (name.toUtf8().size() > 180 || (!name.isEmpty() && name.back().isHighSurrogate()))
        name.chop(1);
    name.remove(lastDotOrSpace);
    if (name.isEmpty())
        name = fallback;
    if (name.startsWith(QLatin1Char('.')))
        name.prepend(QLatin1Char('_'));
    return name;
}

BlueprintFiles projectFiles(const QJsonObject &payload, QString &error)
{
    const QByteArray blueprint = payload.value(QStringLiteral("blueprint")).toString().toUtf8();
    if (blueprint.isEmpty() || blueprint.size() > maxBlueprintBytes) {
        error = tr("Blueprint.txt 不能为空，且大小不能超过 24 MB。");
        return {};
    }
    QByteArray json = blueprint;
    if (json.startsWith("\xef\xbb\xbf"))
        json.remove(0, 3);
    if (!QJsonDocument::fromJson(json).object().value(QStringLiteral("parts")).isArray()) {
        error = tr("Blueprint.txt 不是有效的 SFS 蓝图，或缺少零件数组。");
        return {};
    }
    static const QRegularExpression versionFormat(QStringLiteral("^[0-9]{1,4}(?:\\.[0-9]{1,4}){1,4}$"));
    const QString version = payload.value(QStringLiteral("version")).toString();
    if (!versionFormat.match(version).hasMatch()) {
        error = tr("Version.txt 的游戏版本号无效。");
        return {};
    }

    const QString name = safeInstallName(payload.value(QStringLiteral("name")).toString(), QStringLiteral("火箭蓝图"));
    return {name, blueprint, QByteArray("\"") + version.toLatin1() + "\"\n"};
}

bool writeLocal(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
        && file.write(bytes) == bytes.size() && file.flush();
}

QString stageGameFiles(const SelectedDevice &device, RemoteStaging &stage, const QString &suffix,
                       bool &found, QString &error)
{
    const QString media = QStringLiteral("/sdcard/Android/media/") + sfsPackage;
    const QString data = QStringLiteral("/sdcard/Android/data/") + sfsPackage;
    const QStringList roots{media + suffix, media + QStringLiteral("/files") + suffix,
                            data + QStringLiteral("/files") + suffix};
    const QString stagingName = QStringLiteral(".sfs-qt-stage-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    for (const bool initializeChild : {false, true}) {
        for (const auto &root : roots) {
            const QString candidate = root + QLatin1Char('/') + stagingName;
            QString command;
            if (initializeChild) {
                const QString parent = root.left(root.lastIndexOf(QLatin1Char('/')));
                command = QStringLiteral("if [ ! -d %1 ] && [ -d %2 ]; then "
                    "if ! mkdir %1 2>/dev/null && [ ! -d %1 ]; then printf 'UNWRITABLE'; exit 0; fi; fi; ")
                    .arg(quote(root), quote(parent));
            }
            command += QStringLiteral("if [ -d %1 ]; then "
                "if mkdir %2 2>/dev/null; then printf 'STAGED'; else printf 'UNWRITABLE'; fi; "
                "else printf 'MISSING'; fi").arg(quote(root), quote(candidate));
            const auto response = device.shell(command);
            if (!response.ok) {
                error = adbError(response, tr("无法访问所选设备的 SFS 目录。"));
                return {};
            }
            if (response.output.trimmed() == "STAGED") {
                stage.path = candidate;
                return root;
            }
            found |= response.output.trimmed() == "UNWRITABLE";
        }
        // Prefer an existing but protected game directory to initializing a parallel tree.
        if (found)
            break;
    }
    return {};
}

bool verifyTransfer(const SelectedDevice &device, const QString &remote, const QString &verificationPath,
                    const QByteArray &expected, QString &error)
{
    const auto read = device.run({QStringLiteral("exec-out"), QStringLiteral("cat ") + quote(remote)}, transferTimeout);
    if (read.ok && read.output == expected)
        return true;
    // Some Android/ADB combinations do not support raw shell output. The sync protocol is binary-safe too.
    const auto pull = device.run({QStringLiteral("pull"), remote, verificationPath}, transferTimeout);
    if (!pull.ok) {
        error = adbError(pull, tr("无法从设备读回已传输的文件。"));
        return false;
    }
    QFile copy(verificationPath);
    if (copy.size() == expected.size() && copy.open(QIODevice::ReadOnly) && copy.readAll() == expected)
        return true;
    error = tr("设备文件内容和本机不一致，未发布蓝图。");
    return false;
}

// No-clobber and no-target-directory are both required so concurrent installs preserve an existing item.
CommandResult publishGameFile(const SelectedDevice &device, const QString &source, const QString &destination,
                              bool directory)
{
    const QString test = directory ? QStringLiteral("-d") : QStringLiteral("-f");
    return device.shell(QStringLiteral("if [ -e %1 ] || [ -L %1 ]; then printf 'EXISTS'; "
        "elif mv -n -T %2 %1; then "
        "if [ ! -e %2 ] && [ %3 %1 ]; then printf 'INSTALLED'; "
        "elif [ -e %1 ] || [ -L %1 ]; then printf 'EXISTS'; else exit 1; fi; else exit 1; fi")
        .arg(quote(destination), quote(source), test));
}

QJsonObject publishBlueprint(const SelectedDevice &device, RemoteStaging &stage, const QString &root,
                             const BlueprintFiles &files)
{
    for (int number = 1; number <= 100; ++number) {
        const auto name = number == 1 ? files.name : files.name + QStringLiteral(" (%1)").arg(number);
        const QString destination = root + QLatin1Char('/') + name;
        const auto response = publishGameFile(device, stage.path, destination, true);
        if (!response.ok)
            return failure(adbError(response, tr("无法安全发布蓝图。没有覆盖已有蓝图。")));
        const auto state = response.output.trimmed();
        if (state == "EXISTS")
            continue;
        if (state != "INSTALLED")
            return failure(tr("设备没有确认蓝图安装，请在 SFS 蓝图列表中检查。"));
        stage.path.clear();
        return {{QStringLiteral("ok"), true}, {QStringLiteral("message"), tr("已安装 %1。请在游戏中重新打开蓝图列表。").arg(name)},
                {QStringLiteral("name"), name}, {QStringLiteral("path"), destination}, {QStringLiteral("serial"), device.serial}};
    }
    return failure(tr("当前目录已有太多同名蓝图，请换一个名字再安装。"));
}

std::optional<SelectedDevice> connectedGameDevice(const QString &serial, const QDeadlineTimer &deadline, QString &error)
{
    if (!validSerial(serial)) {
        error = tr("请选择一个有效的 Android 设备。");
        return {};
    }
    const QString program = adbExecutable(error);
    if (program.isEmpty())
        return {};
    const auto devices = connectedDevices(program, error, static_cast<int>(qMin<qint64>(commandTimeout, deadline.remainingTime())));
    if (!error.isEmpty())
        return {};
    QString state;
    for (const auto &listed : devices) {
        const auto item = listed.toObject();
        if (item.value(QStringLiteral("serial")).toString() == serial) {
            if (!state.isEmpty()) {
                error = tr("ADB 返回了重复的设备标识，请重新连接并刷新设备列表。");
                return {};
            }
            state = item.value(QStringLiteral("state")).toString();
        }
    }
    if (state != QStringLiteral("device")) {
        error = state == QStringLiteral("unauthorized") ? tr("设备尚未授权 ADB。请解锁设备并接受 USB 调试授权。")
                  : tr("所选设备未连接或当前不可用。请重新连接并刷新设备列表。");
        return {};
    }
    SelectedDevice device(program, serial, deadline);
    const auto package = device.shell(QStringLiteral("pm path ") + quote(sfsPackage));
    if (!package.ok || !package.output.trimmed().startsWith("package:")) {
        error = !package.ok && (!package.processError.isEmpty() || !package.error.trimmed().isEmpty())
            ? adbError(package, tr("无法检查所选设备是否安装 SFS。"))
            : tr("所选设备未检测到 Spaceflight Simulator。请先安装并运行游戏。");
        return {};
    }
    return device;
}

QJsonObject install(const QJsonObject &payload)
{
    const QDeadlineTimer deadline(installBudget);
    QString error;
    const auto files = projectFiles(payload, error);
    if (!error.isEmpty())
        return failure(error);
    const auto device = connectedGameDevice(payload.value(QStringLiteral("serial")).toString(), deadline, error);
    if (!device)
        return failure(error);
    QTemporaryDir local;
    if (!local.isValid() || !writeLocal(local.filePath(blueprintFile), files.blueprint)
        || !writeLocal(local.filePath(versionFile), files.version))
        return failure(tr("无法在本机暂存蓝图文件。"));

    RemoteStaging stage{*device, {blueprintFile, versionFile}, {}};
    bool found = false;
    const QString root = stageGameFiles(*device, stage, QStringLiteral("/Saving/Blueprints"), found, error);
    if (root.isEmpty()) {
        if (error.isEmpty())
            error = found ? tr("已找到 SFS 蓝图目录，但 Android 不允许 ADB 写入。可先导出蓝图文件，再通过系统文件管理器导入。")
                          : tr("尚未找到 SFS 蓝图目录。请在所选设备上运行游戏，并至少保存一份蓝图来初始化存档目录。");
        return failure(error);
    }
    for (const auto &entry : {std::pair{blueprintFile, files.blueprint}, std::pair{versionFile, files.version}}) {
        const QString remote = stage.path + QLatin1Char('/') + entry.first;
        const auto push = device->run({QStringLiteral("push"), local.filePath(entry.first), remote}, transferTimeout);
        if (!push.ok)
            return failure(adbError(push, tr("无法传输 %1。").arg(entry.first)));
        if (!verifyTransfer(*device, remote, local.filePath(QStringLiteral("readback-") + entry.first), entry.second, error))
            return failure(tr("无法验证 %1。").arg(entry.first) + QLatin1Char('\n') + error);
    }
    return publishBlueprint(*device, stage, root, files);
}

QByteArray fileDigest(QFile &file)
{
    QCryptographicHash digest(QCryptographicHash::Sha256);
    return file.seek(0) && digest.addData(&file) ? digest.result().toHex() : QByteArray();
}

bool verifyPackTransfer(const SelectedDevice &device, const QString &remote, const QByteArray &expected, QString &error)
{
    const auto result = device.shell(QStringLiteral("sha256sum ") + quote(remote));
    if (result.ok) {
        const auto digest = result.output.simplified().split(' ').first().toLower();
        if (digest.size() == expected.size()) {
            if (digest == expected)
                return true;
            error = tr("手机上的包与本机生成的文件不一致，请重试。");
            return false;
        }
    }

    // Older Android images may omit sha256sum. Read back through the binary-safe ADB sync protocol.
    QTemporaryDir copyDir;
    if (!copyDir.isValid()) {
        error = tr("无法在本机暂存回读的 .pack。");
        return false;
    }
    QFile copy(copyDir.filePath(stagedPackFile));
    const auto pull = device.run({QStringLiteral("pull"), remote, copy.fileName()}, transferTimeout);
    if (!pull.ok) {
        error = adbError(pull, tr("无法从设备读回 .pack 进行验证。"));
        return false;
    }
    if (copy.open(QIODevice::ReadOnly) && fileDigest(copy) == expected)
        return true;
    error = tr("手机上的包与本机生成的文件不一致，请重试。");
    return false;
}

QByteArray packDigest(const QString &path)
{
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return {};
    // SFS .pack files wrap the platform's Unity asset bundle in JSON.
    const auto root = QJsonDocument::fromJson(bytes).object();
    const auto header = QByteArray::fromBase64(root.value(QStringLiteral("AndroidBuild")).toString().left(12).toLatin1());
    if (!header.startsWith(QByteArray("UnityFS\0", 8)))
        return {};
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

QJsonObject installPack(const QString &serial, const QString &localPath, QString name)
{
    const QDeadlineTimer deadline(packInstallBudget);
    const QByteArray digest = packDigest(localPath);
    if (digest.isEmpty())
        return failure(tr("无法验证本机生成的 Android .pack。"));

    name = name.trimmed();
    if (name.endsWith(QStringLiteral(".pack"), Qt::CaseInsensitive))
        name.chop(5);
    name = safeInstallName(name, QStringLiteral("SFS 零件"));

    QString error;
    const auto device = connectedGameDevice(serial, deadline, error);
    if (!device)
        return failure(error);

    RemoteStaging stage{*device, {stagedPackFile}, {}};
    bool found = false;
    const QString root = stageGameFiles(*device, stage, QStringLiteral("/Mods/Custom_Assets/Parts"), found, error);
    if (root.isEmpty()) {
        if (error.isEmpty())
            error = found ? tr("已找到 SFS 自定义零件目录，但 Android 不允许 ADB 写入。可先保存 .pack，再手动放入游戏目录。")
                          : tr("尚未找到 SFS 自定义零件目录。请先在设备上运行支持自定义零件的游戏版本，再重试。");
        return failure(error);
    }
    const QString base = root + QLatin1Char('/') + name;
    const QString filename = name + QStringLiteral(".pack");
    const QString destination = base + QStringLiteral(".pack");
    const auto existing = device->shell(QStringLiteral(
        "for numbered in %1' ('[2-9]').pack' %1' ('[1-9][0-9]').pack' %1' (100).pack'; do "
        "if [ -e \"$numbered\" ] || [ -L \"$numbered\" ]; then printf 'NUMBERED'; exit 0; fi; done; "
        "if [ -f %2 ] && [ ! -L %2 ]; then printf 'FILE'; "
        "elif [ -e %2 ] || [ -L %2 ]; then printf 'OCCUPIED'; else printf 'VACANT'; fi")
        .arg(quote(base), quote(destination)));
    if (!existing.ok)
        return failure(adbError(existing, tr("无法检查设备上的同名零件包。")));
    const auto state = existing.output.trimmed();
    if (state == "NUMBERED")
        return failure(tr("发现 %1 的旧编号副本。请先将这些副本移出 SFS 自定义零件目录，再重试安装，以免游戏同时加载同一套零件。").arg(filename));

    const QString occupied = tr("设备上已有同名文件 %1。请先备份并移出旧包，再安装新版。").arg(filename);
    const bool alreadyInstalled = state == "FILE";
    if (alreadyInstalled) {
        if (!verifyPackTransfer(*device, destination, digest, error))
            return failure(occupied);
    } else {
        if (state != "VACANT")
            return failure(occupied);
        const QString remote = stage.path + QLatin1Char('/') + stagedPackFile;
        const auto push = device->run({QStringLiteral("push"), localPath, remote}, transferTimeout);
        if (!push.ok)
            return failure(adbError(push, tr("无法传输 .pack。")));
        if (!verifyPackTransfer(*device, remote, digest, error))
            return failure(error);
        const auto response = publishGameFile(*device, remote, destination, false);
        if (!response.ok)
            return failure(adbError(response, tr("无法安全发布 .pack。")));
        const auto published = response.output.trimmed();
        if (published == "EXISTS")
            return failure(occupied);
        if (published != "INSTALLED")
            return failure(tr("设备没有确认 .pack 安装，请在 SFS 自定义零件目录中检查。"));
    }
    const auto message = alreadyInstalled ? tr("设备上已有相同的 %1。")
                                         : tr("已安装 %1。重新启动游戏后可在自定义零件中查看。");
    return {{QStringLiteral("ok"), true}, {QStringLiteral("message"), message.arg(filename)},
            {QStringLiteral("name"), filename}, {QStringLiteral("path"), destination}, {QStringLiteral("serial"), serial},
            {QStringLiteral("alreadyInstalled"), alreadyInstalled}};
}

template<class Work>
void inBackground(QObject *context, AdbBlueprintReply reply, Work work)
{
    if (!context || !reply)
        return;
    const auto result = std::make_shared<QJsonObject>();
    auto *thread = QThread::create([result, work = std::move(work)] { *result = work(); });
    QObject::connect(thread, &QThread::finished, context,
                     [result, reply = std::move(reply)] { reply(*result); }, Qt::QueuedConnection);
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

} // namespace

void queryAdbDevices(QObject *context, AdbBlueprintReply reply)
{
    inBackground(context, std::move(reply), [] {
        QString error;
        const QString program = adbExecutable(error);
        const auto devices = program.isEmpty() ? QJsonArray() : connectedDevices(program, error);
        if (!error.isEmpty())
            return failure(error);
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("devices"), devices},
                           {QStringLiteral("message"), devices.isEmpty() ? tr("没有检测到 Android 设备。请开启 USB 调试或启动模拟器。") : QString()}};
    });
}

void installAdbBlueprint(QObject *context, const QJsonObject &payload, AdbBlueprintReply reply)
{
    inBackground(context, std::move(reply), [payload] { return install(payload); });
}

void installAdbPack(QObject *context, const QString &serial, const QString &localPath, const QString &name,
                    AdbBlueprintReply reply)
{
    inBackground(context, std::move(reply), [serial, localPath, name] { return installPack(serial, localPath, name); });
}
