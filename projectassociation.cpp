#include "projectassociation.h"

#include <QDir>
#include <QFileInfo>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlobj.h>

#include <utility>
#include <vector>
#endif

namespace {

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

#ifdef Q_OS_WIN

constexpr wchar_t projectType[] = L"SFS.PartEditor.Project";
constexpr wchar_t extension[] = L".sfsproj";
constexpr wchar_t extensionKey[] = L"Software\\Classes\\.sfsproj";
constexpr wchar_t openWithKey[] = L"Software\\Classes\\.sfsproj\\OpenWithProgids";
constexpr wchar_t typeKey[] = L"Software\\Classes\\SFS.PartEditor.Project";
constexpr wchar_t iconKey[] = L"Software\\Classes\\SFS.PartEditor.Project\\DefaultIcon";
constexpr wchar_t commandKey[] = L"Software\\Classes\\SFS.PartEditor.Project\\shell\\open\\command";
constexpr wchar_t userChoiceKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.sfsproj\\UserChoice";
constexpr wchar_t userChoiceName[] = L"ProgId";

const QString typeName = QStringLiteral("SFS 零件编辑器工程");

bool isMissing(LSTATUS status)
{
    return status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND;
}

bool registryError(QString *error, const QString &action, LSTATUS status)
{
    LPWSTR message = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                       | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, DWORD(status), 0, reinterpret_cast<LPWSTR>(&message), 0, nullptr);
    const QString detail = QString::fromWCharArray(message ? message : L"").trimmed();
    if (message)
        LocalFree(message);
    return fail(error, QStringLiteral("%1（Windows 错误 %2）%3")
                           .arg(action, QString::number(status), detail));
}

LSTATUS readString(HKEY root, const wchar_t *path, const wchar_t *name, QString &value)
{
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND;
    DWORD size = 0;
    LSTATUS status = RegGetValueW(root, path, name, flags, nullptr, nullptr, &size);
    if (status != ERROR_SUCCESS)
        return status;
    std::vector<wchar_t> text(size / sizeof(wchar_t) + 1);
    size = DWORD(text.size() * sizeof(wchar_t));
    status = RegGetValueW(root, path, name, flags, nullptr, text.data(), &size);
    if (status == ERROR_SUCCESS)
        value = QString::fromWCharArray(text.data());
    return status;
}

LSTATUS writeValue(const wchar_t *path, const wchar_t *name, DWORD type, const BYTE *data, DWORD length)
{
    HKEY key = nullptr;
    const LSTATUS opened = RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, nullptr, REG_OPTION_NON_VOLATILE,
                                           KEY_SET_VALUE, nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS)
        return opened;
    const LSTATUS result = RegSetValueExW(key, name, 0, type, data, length);
    RegCloseKey(key);
    return result;
}

LSTATUS writeString(const wchar_t *path, const QString &value)
{
    const DWORD length = DWORD((value.size() + 1) * sizeof(wchar_t));
    return writeValue(path, nullptr, REG_SZ, reinterpret_cast<const BYTE *>(value.utf16()), length);
}

LSTATUS deleteValue(const wchar_t *path, const wchar_t *name)
{
    HKEY key = nullptr;
    const LSTATUS opened = RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_SET_VALUE, &key);
    if (opened != ERROR_SUCCESS)
        return isMissing(opened) ? ERROR_SUCCESS : opened;
    const LSTATUS result = RegDeleteValueW(key, name);
    RegCloseKey(key);
    return isMissing(result) ? ERROR_SUCCESS : result;
}

LSTATUS deleteMatchingString(const wchar_t *path, const QString &expected)
{
    QString actual;
    const LSTATUS status = readString(HKEY_CURRENT_USER, path, nullptr, actual);
    if (isMissing(status) || status == ERROR_UNSUPPORTED_TYPE)
        return ERROR_SUCCESS;
    if (status != ERROR_SUCCESS)
        return status;
    return actual.compare(expected, Qt::CaseInsensitive) == 0 ? deleteValue(path, nullptr) : ERROR_SUCCESS;
}

struct Location
{
    QString command;
    QString icon;
};

Location locationFor(const QString &executable)
{
    const QFileInfo info(executable);
    if (!info.isFile())
        return {};
    const QString path = QDir::toNativeSeparators(info.canonicalFilePath());
    if (path.isEmpty())
        return {};
    return {QLatin1Char('"') + path + QStringLiteral("\" \"%1\""),
            QStringLiteral("\"%1\",-102").arg(path)};
}

void refreshExplorer()
{
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

#endif // Q_OS_WIN

} // namespace

bool ProjectAssociation::registerCurrentUser(const QString &executable, QString *error)
{
    if (error)
        error->clear();

#ifdef Q_OS_WIN
    const Location location = locationFor(executable);
    if (location.command.isEmpty())
        return fail(error, QStringLiteral("找不到要注册的 SFS 零件编辑器程序。"));

    for (const auto &[path, value] : {
             std::pair<const wchar_t *, QString>{typeKey, typeName},
             std::pair<const wchar_t *, QString>{iconKey, location.icon},
             std::pair<const wchar_t *, QString>{commandKey, location.command},
         }) {
        const LSTATUS status = writeString(path, value);
        if (status != ERROR_SUCCESS)
            return registryError(error, QStringLiteral("无法注册工程文件类型"), status);
    }

    LSTATUS status = writeValue(openWithKey, projectType, REG_NONE, nullptr, 0);
    if (status != ERROR_SUCCESS)
        return registryError(error, QStringLiteral("无法添加工程文件打开方式"), status);

    // Respect both Explorer's explicit per-user choice and any registered default.
    // Never create or edit the protected UserChoice key.
    struct Selection
    {
        HKEY root;
        const wchar_t *path;
        const wchar_t *name;
    };
    const Selection defaults[] = {{HKEY_CURRENT_USER, userChoiceKey, userChoiceName},
                                  {HKEY_CURRENT_USER, extensionKey, nullptr},
                                  {HKEY_CLASSES_ROOT, extension, nullptr}};
    for (const Selection &entry : defaults) {
        DWORD size = 0;
        status = RegGetValueW(entry.root, entry.path, entry.name, RRF_RT_ANY | RRF_NOEXPAND,
                              nullptr, nullptr, &size);
        if (status == ERROR_SUCCESS) {
            refreshExplorer();
            return true;
        }
        if (!isMissing(status))
            return registryError(error, QStringLiteral("无法检查工程文件的默认打开方式"), status);
    }

    status = writeString(extensionKey, QString::fromWCharArray(projectType));
    if (status != ERROR_SUCCESS)
        return registryError(error, QStringLiteral("无法设置工程文件的默认打开方式"), status);
    refreshExplorer();
    return true;
#else
    Q_UNUSED(executable)
    return fail(error, QStringLiteral("工程文件的系统关联仅支持 Windows。"));
#endif
}

bool ProjectAssociation::unregisterCurrentUser(const QString &executable, QString *error)
{
    if (error)
        error->clear();

#ifdef Q_OS_WIN
    const Location location = locationFor(executable);
    if (location.command.isEmpty())
        return fail(error, QStringLiteral("找不到要解除关联的 SFS 零件编辑器程序。"));

    QString command;
    LSTATUS status = readString(HKEY_CURRENT_USER, commandKey, nullptr, command);
    if (isMissing(status))
        return true;
    if (status == ERROR_UNSUPPORTED_TYPE || (status == ERROR_SUCCESS
            && command.compare(location.command, Qt::CaseInsensitive) != 0)) {
        return fail(error, QStringLiteral("工程文件注册指向另一个程序。"));
    }
    if (status != ERROR_SUCCESS)
        return registryError(error, QStringLiteral("无法检查工程文件类型"), status);

    const QString type = QString::fromWCharArray(projectType);
    QString userChoice;
    status = readString(HKEY_CURRENT_USER, userChoiceKey, userChoiceName, userChoice);
    if (status == ERROR_SUCCESS && userChoice.compare(type, Qt::CaseInsensitive) == 0)
        return fail(error, QStringLiteral("请先在 Windows 设置中更改 .sfsproj 的默认应用。"));
    if (!isMissing(status) && status != ERROR_SUCCESS)
        return registryError(error, QStringLiteral("无法检查工程文件的默认应用"), status);

    // Remove just the values owned by this registration. Leave other handlers,
    // verbs, and UserChoice intact. Remove the owned command last to allow retry.
    status = deleteValue(openWithKey, projectType);
    if (status != ERROR_SUCCESS)
        return registryError(error, QStringLiteral("无法移除工程文件打开方式"), status);
    for (const auto &[path, value] : {
             std::pair<const wchar_t *, QString>{extensionKey, type},
             std::pair<const wchar_t *, QString>{iconKey, location.icon},
             std::pair<const wchar_t *, QString>{typeKey, typeName},
             std::pair<const wchar_t *, QString>{commandKey, location.command},
         }) {
        status = deleteMatchingString(path, value);
        if (status != ERROR_SUCCESS)
            return registryError(error, QStringLiteral("无法解除工程文件关联"), status);
    }
    refreshExplorer();
    return true;
#else
    Q_UNUSED(executable)
    return fail(error, QStringLiteral("工程文件的系统关联仅支持 Windows。"));
#endif
}
