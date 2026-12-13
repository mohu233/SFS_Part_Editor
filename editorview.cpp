#include "editorview.h"
#include "adbblueprint.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QLabel>
#include <QLibrary>
#include <QLockFile>
#include <QMimeDatabase>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>
#include <WebView2.h>

#include <atomic>
#include <functional>
#include <utility>

using Microsoft::WRL::ComPtr;

namespace {
constexpr auto origin = L"https://sfs-editor.local/";
constexpr auto host = "sfs-editor.local";
constexpr auto resourcePrefix = ":/sfs-editor";
constexpr auto nativePreviewFile = "native-previews.json";
constexpr qint64 nativePreviewLimit = 24 * 1024 * 1024;

QString blueprintArtworkDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return base.isEmpty() ? QString() : QDir(base).filePath(QStringLiteral("BlueprintArtwork"));
}

bool saveNativePreviewCache(const QByteArray &bytes, const QJsonObject &source)
{
    const QString directory = blueprintArtworkDirectory();
    if (directory.isEmpty() || !QDir().mkpath(directory))
        return false;
    const QString path = QDir(directory).filePath(QLatin1String(nativePreviewFile));
    QLockFile lock(path + QStringLiteral(".lock"));
    if (!lock.tryLock())
        return false;
    {
        QFile previous(path);
        if (previous.open(QIODevice::ReadOnly) && previous.size() <= nativePreviewLimit) {
            const QByteArray stored = previous.readAll();
            if (stored == bytes)
                return true;
            const QJsonObject cached = QJsonDocument::fromJson(stored).object();
            // A career game may expose fewer parts than the existing sandbox cache.
            if (cached.value(QStringLiteral("schema")).toInt() == 1
                && cached.value(QStringLiteral("state")) == QStringLiteral("ready")
                && cached.value(QStringLiteral("version")) == source.value(QStringLiteral("version"))
                && cached.value(QStringLiteral("parts")).toObject().size() > source.value(QStringLiteral("parts")).toObject().size())
                return true;
        }
    }
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

GUID interfaceId(const wchar_t *id)
{
    GUID guid{};
    CLSIDFromString(id, &guid);
    return guid;
}

// The SDK supplies MIDL UUID attributes for MSVC, which MinGW does not use
// to implement __uuidof. Use the same interface IDs for COM negotiation.
template <typename Interface, typename Signature = decltype(&Interface::Invoke)>
class Completion;

template <typename Interface, typename... Args>
class Completion<Interface, HRESULT (STDMETHODCALLTYPE Interface::*)(Args...)> final
    : public Interface
{
public:
    Completion(const GUID &iid, std::function<HRESULT(Args...)> fn)
        : iid(iid), fn(std::move(fn))
    {
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID requested, void **object) override
    {
        if (!object)
            return E_POINTER;
        *object = nullptr;
        if (!IsEqualIID(requested, IID_IUnknown) && !IsEqualIID(requested, iid))
            return E_NOINTERFACE;
        *object = static_cast<Interface *>(this);
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = --references;
        if (!count)
            delete this;
        return count;
    }

    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override { return fn(args...); }

private:
    std::atomic<ULONG> references{1};
    const GUID iid;
    std::function<HRESULT(Args...)> fn;
};

template <typename Interface, typename Function>
ComPtr<Interface> callback(const wchar_t *iid, Function fn)
{
    ComPtr<Interface> result;
    result.Attach(new Completion<Interface>(interfaceId(iid), std::move(fn)));
    return result;
}

template <typename Getter>
QString readString(Getter getter)
{
    wchar_t *raw = nullptr;
    const HRESULT result = getter(&raw);
    const QString value = SUCCEEDED(result) && raw ? QString::fromWCharArray(raw) : QString();
    CoTaskMemFree(raw);
    return value;
}

bool editorUrl(const QUrl &url)
{
    return url.scheme() == QStringLiteral("https") && url.host() == QLatin1String(host)
        && url.port(443) == 443 && url.userInfo().isEmpty();
}

HRESULT replyToAsset(ICoreWebView2Environment *environment,
                     ICoreWebView2WebResourceRequestedEventArgs *event)
{
    ComPtr<ICoreWebView2WebResourceRequest> request;
    HRESULT result = event->get_Request(request.GetAddressOf());
    if (FAILED(result))
        return result;

    const QUrl address(readString([&request](auto text) { return request->get_Uri(text); }));
    const QString method = readString([&request](auto text) { return request->get_Method(text); });
    QString path = address.path();
    if (path == QStringLiteral("/"))
        path = QStringLiteral("/index.html");

    const QString originalsPrefix = QStringLiteral("/blueprint-originals/");
    const bool original = path.startsWith(originalsPrefix);
    bool nativeCache = false;
    QString assetPath = QLatin1String(resourcePrefix) + path;
    if (original) {
        static const QRegularExpression pngName(QStringLiteral(R"(^[A-Za-z0-9][A-Za-z0-9 _.\-]{0,95}\.png$)"));
        const QString name = path.mid(originalsPrefix.size());
        const QString base = blueprintArtworkDirectory();
        nativeCache = name == QLatin1String(nativePreviewFile);
        assetPath = !base.isEmpty() && (nativeCache || name == QStringLiteral("index.json") || pngName.match(name).hasMatch())
            ? QDir(base).filePath(name) : QString();
    }
    QFile asset(assetPath);
    const bool found = editorUrl(address) && method == QStringLiteral("GET") && !assetPath.isEmpty()
        && asset.open(QIODevice::ReadOnly) && (!original || asset.size() <= (nativeCache ? nativePreviewLimit : 12 * 1024 * 1024));
    const QString mime = found
        ? QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name()
        : QStringLiteral("text/plain");
    const QByteArray content = found ? asset.readAll() : QByteArray("Not found");
    const std::wstring headers = (QStringLiteral("Content-Type: %1\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff").arg(mime)).toStdWString();

    ComPtr<IStream> stream;
    result = CreateStreamOnHGlobal(nullptr, TRUE, stream.GetAddressOf());
    if (SUCCEEDED(result))
        result = stream->Write(content.constData(), static_cast<ULONG>(content.size()), nullptr);
    if (SUCCEEDED(result))
        result = stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr);
    if (FAILED(result))
        return result;

    ComPtr<ICoreWebView2WebResourceResponse> response;
    result = environment->CreateWebResourceResponse(stream.Get(), found ? 200 : 404,
        found ? L"OK" : L"Not Found", headers.c_str(), response.GetAddressOf());
    return SUCCEEDED(result) ? event->put_Response(response.Get()) : result;
}

QString profileDirectory()
{
    const QString directory = qEnvironmentVariable("SFS_EDITOR_PROFILE_DIR");
    return directory.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/WebView2")
        : QDir(directory).absolutePath();
}

QString chooseDownloadPath(QWidget *parent, ICoreWebView2DownloadStartingEventArgs *args)
{
    const QString proposed = readString([args](auto text) { return args->get_ResultFilePath(text); });
    const QString suffix = QFileInfo(proposed).suffix().toLower();
    const QString filter = suffix == QStringLiteral("png") ? QObject::tr("PNG 图像 (*.png)")
        : suffix == QStringLiteral("json") ? QObject::tr("JSON 文件 (*.json)")
        : suffix == QStringLiteral("txt") ? QObject::tr("文本文档 (*.txt)")
        : QObject::tr("所有文件 (*)");
    return QFileDialog::getSaveFileName(parent, QObject::tr("保存文件"), proposed, filter);
}
}

struct EditorView::Impl
{
    bool started = false;
    bool exportingPack = false;
    QLabel *status = nullptr;
    QNetworkAccessManager *previewConnection = nullptr;
    QByteArray lastPreviewCacheDigest;
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> webview;
};

EditorView::EditorView(QWidget *parent)
    : QWidget(parent), impl(std::make_unique<Impl>())
{
    setAttribute(Qt::WA_NativeWindow);
    setFocusPolicy(Qt::StrongFocus);
    impl->status = new QLabel(tr("正在载入零件编辑器…"), this);
    impl->status->setAlignment(Qt::AlignCenter);
    impl->status->setWordWrap(true);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(impl->status);
}

EditorView::~EditorView()
{
    if (impl->controller)
        impl->controller->Close();
}

void EditorView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!impl->started) {
        impl->started = true;
        start();
    }
}

void EditorView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    resizeSurface();
}

void EditorView::focusInEvent(QFocusEvent *event)
{
    QWidget::focusInEvent(event);
    if (impl->controller)
        impl->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void EditorView::resizeSurface()
{
    if (!impl->controller)
        return;
    RECT rect{};
    GetClientRect(reinterpret_cast<HWND>(winId()), &rect);
    impl->controller->put_Bounds(rect);
    impl->controller->NotifyParentWindowPositionChanged();
}

void EditorView::showError(const QString &text, long code)
{
    if (impl->controller) {
        impl->controller->Close();
        impl->controller.Reset();
    }
    impl->status->setText(code ? text + tr("\n错误代码 0x%1").arg(static_cast<quint32>(code), 8, 16, QLatin1Char('0'))
                              : text);
    impl->status->show();
}

void EditorView::exportResult(const QString &type, const QString &id, bool ok, const QString &message, bool canceled)
{
    postWebResult({
        {QStringLiteral("type"), type},
        {QStringLiteral("id"), id},
        {QStringLiteral("ok"), ok},
        {QStringLiteral("canceled"), canceled},
        {QStringLiteral("message"), message},
    });
}

void EditorView::postWebResult(const QJsonObject &result)
{
    if (!impl->webview)
        return;
    impl->webview->PostWebMessageAsJson(QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))
        .toStdWString().c_str());
}

void EditorView::loadNativePartPreviews(const QString &id)
{
    if (!impl->previewConnection) {
        impl->previewConnection = new QNetworkAccessManager(this);
        impl->previewConnection->setProxy(QNetworkProxy::NoProxy);
    }

    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:18485/v1/previews")));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(3500);
    auto *reply = impl->previewConnection->get(request);
    const auto buffer = std::make_shared<QByteArray>();
    const auto collect = [reply, buffer] {
        if (reply->bytesAvailable() > nativePreviewLimit - buffer->size()) {
            reply->abort();
            return;
        }
        buffer->append(reply->readAll());
    };
    connect(reply, &QIODevice::readyRead, this, collect);
    connect(reply, &QNetworkReply::finished, this, [this, id, reply, buffer, collect] {
        const bool received = reply->error() == QNetworkReply::NoError
            && reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
        if (received)
            collect();
        const QJsonObject source = received ? QJsonDocument::fromJson(*buffer).object() : QJsonObject();
        const bool ok = source.value(QStringLiteral("schema")).toInt() == 1
            && source.value(QStringLiteral("parts")).isObject();
        if (ok && source.value(QStringLiteral("state")) == QStringLiteral("ready")
            && !source.value(QStringLiteral("version")).toString().isEmpty()
            && !source.value(QStringLiteral("parts")).toObject().isEmpty()) {
            const QByteArray digest = QCryptographicHash::hash(*buffer, QCryptographicHash::Sha256);
            if (digest != impl->lastPreviewCacheDigest && saveNativePreviewCache(*buffer, source))
                impl->lastPreviewCacheDigest = digest;
        }
        postWebResult({
            {QStringLiteral("type"), QStringLiteral("native-part-previews-result")},
            {QStringLiteral("id"), id},
            {QStringLiteral("ok"), ok},
            {QStringLiteral("message"), ok ? QString() : tr("未读取到游戏原图，请检查 Steam 游戏与原版预览插件。")},
            {QStringLiteral("source"), ok ? source : QJsonObject()},
        });
        reply->deleteLater();
    });
}

void EditorView::handleAdbRequest(const QString &type, const QString &id, const QJsonObject &payload)
{
    const auto reply = [this, responseType = type + QStringLiteral("-result"), id](const QJsonObject &result) {
        QJsonObject message = result;
        message.insert(QStringLiteral("type"), responseType);
        message.insert(QStringLiteral("id"), id);
        postWebResult(message);
    };
    if (type == QStringLiteral("adb-devices"))
        queryAdbDevices(this, reply);
    else
        installAdbBlueprint(this, payload, reply);
}

void EditorView::exportBlueprint(const QString &id, const QJsonObject &payload)
{
    const auto reply = [this, &id](bool ok, const QString &message, bool canceled = false) {
        exportResult(QStringLiteral("blueprint-export-result"), id, ok, message, canceled);
    };
    const QByteArray blueprint = payload.value(QStringLiteral("blueprint")).toString().toUtf8();
    if (blueprint.isEmpty() || blueprint.size() > 24 * 1024 * 1024
        || !QJsonDocument::fromJson(blueprint).object().value(QStringLiteral("parts")).isArray()) {
        reply(false, tr("无法导出此蓝图。Blueprint.txt 必须包含零件数组，并小于 24 MB。"));
        return;
    }
    QString name = payload.value(QStringLiteral("name")).toString().left(100).trimmed();
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]")), QStringLiteral("_"));
    name.remove(QRegularExpression(QStringLiteral("[. ]+$")));
    if (name.isEmpty())
        name = QStringLiteral("火箭蓝图");
    const QRegularExpression reserved(QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\\.|$)"),
                                      QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(name).hasMatch())
        name.prepend(QLatin1Char('_'));

    const QString version = payload.value(QStringLiteral("version")).toString();
    const QRegularExpression versionFormat(QStringLiteral("^[0-9]{1,4}(?:\\.[0-9]{1,4}){1,4}$"));
    if (!versionFormat.match(version).hasMatch()) {
        reply(false, tr("无法导出此蓝图。游戏版本号无效。"));
        return;
    }

    const QString path = QFileDialog::getExistingDirectory(this, tr("选择保存 SFS 蓝图的目录"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    if (path.isEmpty()) {
        reply(false, QString(), true);
        return;
    }

    QDir parent(path);
    QTemporaryDir staging(parent.filePath(QStringLiteral(".sfs-blueprint-XXXXXX")));
    const auto write = [&staging](const QString &fileName, const QByteArray &bytes) {
        QFile file(staging.filePath(fileName));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
    };
    const QByteArray versionText = QByteArray("\"") + version.toLatin1() + "\"\n";
    if (!staging.isValid() || !write(QStringLiteral("Blueprint.txt"), blueprint)
        || !write(QStringLiteral("Version.txt"), versionText)) {
        reply(false, tr("无法写入蓝图文件。"));
        return;
    }

    const QString temporary = QFileInfo(staging.path()).fileName();
    for (int number = 1; number <= 100; ++number) {
        const QString destination = number == 1 ? name : name + QStringLiteral(" (%1)").arg(number);
        if (QFileInfo::exists(parent.filePath(destination)))
            continue;
        if (parent.rename(temporary, destination)) {
            staging.setAutoRemove(false);
            reply(true, tr("已导出 %1").arg(QDir::toNativeSeparators(parent.filePath(destination))));
            return;
        }
        break;
    }
    reply(false, tr("无法创建蓝图文件夹。请选择可写的目录。"));
}

void EditorView::exportPack(const QString &id, const QJsonObject &request, bool installOnDevice)
{
    const QString type = installOnDevice ? QStringLiteral("adb-pack-install-result") : QStringLiteral("solar-pack-result");
    const auto fail = [this, type, id](const QString &message, bool canceled = false) {
        exportResult(type, id, false, message, canceled);
    };
    if (impl->exportingPack) {
        fail(tr("正在导出或安装另一份零件包。"));
        return;
    }
    const QJsonObject payload = installOnDevice ? request.value(QStringLiteral("pack")).toObject() : request;
    const QString serial = installOnDevice ? request.value(QStringLiteral("serial")).toString() : QString();
    if (payload.isEmpty() || (installOnDevice && (serial.isEmpty() || serial.size() > 128))) {
        fail(tr("请先选择设备和可导出的零件包。"));
        return;
    }
    const QString exporter = QCoreApplication::applicationDirPath()
        + QStringLiteral("/SFS-Solar-Pack-Exporter.exe");
    if (!QFileInfo::exists(exporter)) {
        fail(tr("找不到随 Qt 编辑器部署的 SFS 零件包导出器。"));
        return;
    }

    const QByteArray serialized = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (serialized.size() > 48 * 1024 * 1024) {
        fail(tr("动画和贴图文件过大，请降低导出分辨率。"));
        return;
    }

    const auto work = std::make_shared<QTemporaryDir>();
    if (!work->isValid()) {
        fail(tr("无法创建零件包临时目录。"));
        return;
    }

    impl->exportingPack = true;
    QString name = payload.value(QStringLiteral("name")).toString().trimmed().left(80);
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    if (name.isEmpty())
        name = QStringLiteral("SFS-MOD");
    const QString defaultName = name + QStringLiteral("-Android.pack");
    QString path = work->filePath(QStringLiteral("output.pack"));
    if (!installOnDevice) {
        path = QFileDialog::getSaveFileName(this, tr("导出 SFS Android 零件包"),
            QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).filePath(defaultName),
            tr("SFS 零件包 (*.pack)"));
        if (path.isEmpty()) {
            impl->exportingPack = false;
            fail(QString(), true);
            return;
        }
        if (!path.endsWith(QStringLiteral(".pack"), Qt::CaseInsensitive))
            path += QStringLiteral(".pack");
    }
    const QString input = work->filePath(QStringLiteral("part-export.json"));
    QFile json(input);
    if (!json.open(QIODevice::WriteOnly) || json.write(serialized) != serialized.size() || !json.flush()) {
        impl->exportingPack = false;
        fail(tr("无法写入临时零件包数据。"));
        return;
    }
    json.close();

    auto *process = new QProcess(this);
    const auto finish = [this, work, type, id](QJsonObject result) {
        impl->exportingPack = false;
        result.insert(QStringLiteral("type"), type);
        result.insert(QStringLiteral("id"), id);
        postWebResult(result);
    };
    connect(process, &QProcess::finished, this, [this, process, path, serial, defaultName, installOnDevice, finish]
            (int code, QProcess::ExitStatus status) {
        const bool ok = status == QProcess::NormalExit && code == 0 && QFileInfo(path).size() > 0;
        const QString detail = QString::fromUtf8(process->readAllStandardError()).trimmed();
        const bool timedOut = process->property("exportTimedOut").toBool();
        process->deleteLater();
        if (ok && installOnDevice) {
            installAdbPack(this, serial, path, defaultName, finish);
            return;
        }
        const QString message = ok ? tr("已导出 %1").arg(QFileInfo(path).fileName())
            : timedOut ? tr("打包超时，请降低导出分辨率或分装配导出。")
            : detail.isEmpty() ? tr("SFS 零件包导出失败。") : detail;
        finish({{QStringLiteral("ok"), ok}, {QStringLiteral("message"), message}});
    });
    connect(process, &QProcess::errorOccurred, this, [process, finish](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        finish({{QStringLiteral("ok"), false},
                {QStringLiteral("message"), tr("无法启动 SFS 导出器。\n%1").arg(process->errorString())}});
        process->deleteLater();
    });
    QTimer::singleShot(300'000, process, [process] {
        if (process->state() == QProcess::NotRunning)
            return;
        process->setProperty("exportTimedOut", true);
        process->kill();
    });
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
    process->setProgram(exporter);
    process->setArguments({input, path});
    process->setWorkingDirectory(work->path());
    process->start();
}

void EditorView::start()
{
    using Creator = HRESULT (STDAPICALLTYPE *)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions *,
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);

    static QLibrary loader(QCoreApplication::applicationDirPath() + QStringLiteral("/WebView2Loader.dll"));
    loader.setLoadHints(QLibrary::PreventUnloadHint);
    const auto create = reinterpret_cast<Creator>(loader.resolve("CreateCoreWebView2EnvironmentWithOptions"));
    if (!create) {
        showError(tr("无法加载 WebView2Loader.dll。\n%1").arg(loader.errorString()));
        return;
    }

    const QString directory = profileDirectory();
    if (!QDir().mkpath(directory)) {
        showError(tr("无法创建编辑器数据目录。\n%1").arg(directory));
        return;
    }

    const QPointer<EditorView> self(this);
    auto controllerReady = callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
        L"{6c4819f3-c9b7-4260-8127-c9f5bde7f68c}", [self](HRESULT status, ICoreWebView2Controller *controller) {
        if (!self) {
            if (controller)
                controller->Close();
            return S_OK;
        }
        if (FAILED(status) || !controller) {
            self->showError(tr("无法在 Qt 窗口中启动编辑器。"), status);
            return S_OK;
        }

        auto &impl = *self->impl;
        impl.controller = controller;
        HRESULT result = controller->get_CoreWebView2(impl.webview.GetAddressOf());
        if (FAILED(result) || !impl.webview) {
            self->showError(tr("无法获得编辑器页面。"), result);
            return S_OK;
        }

        EventRegistrationToken token{};
        const auto resource = callback<ICoreWebView2WebResourceRequestedEventHandler>(
            L"{ab00b74c-15f1-4646-80e8-e76341d25d71}",
            [self](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *args) {
                return self ? replyToAsset(self->impl->environment.Get(), args) : S_OK;
            });
        result = impl.webview->AddWebResourceRequestedFilter(L"https://sfs-editor.local/*",
            COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
        if (SUCCEEDED(result))
            result = impl.webview->add_WebResourceRequested(resource.Get(), &token);
        if (FAILED(result)) {
            self->showError(tr("无法载入内置编辑器资源。"), result);
            return S_OK;
        }

        const auto navigation = callback<ICoreWebView2NavigationStartingEventHandler>(
            L"{9adbe429-f36d-432b-9ddc-f8881fbd76e3}",
            [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) {
                const QUrl target(readString([args](auto text) { return args->get_Uri(text); }));
                return editorUrl(target) ? S_OK : args->put_Cancel(TRUE);
            });
        impl.webview->add_NavigationStarting(navigation.Get(), &token);

        const auto messages = callback<ICoreWebView2WebMessageReceivedEventHandler>(
            L"{57213f19-00e6-49fa-8e07-898ea01ecbd2}",
            [self](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) {
                const QUrl source(readString([args](auto text) { return args->get_Source(text); }));
                if (!self || !editorUrl(source))
                    return S_OK;
                const QString message = readString([args](auto text) { return args->get_WebMessageAsJson(text); });
                const QJsonObject request = QJsonDocument::fromJson(message.toUtf8()).object();
                const QString type = request.value(QStringLiteral("type")).toString();
                const bool adbRequest = type == QStringLiteral("adb-devices") || type == QStringLiteral("adb-blueprint-install");
                const bool previewsRequest = type == QStringLiteral("native-part-previews");
                const bool installPack = type == QStringLiteral("adb-pack-install");
                if (!adbRequest && !previewsRequest && !installPack && type != QStringLiteral("export-solar-pack")
                    && type != QStringLiteral("export-blueprint"))
                    return S_OK;
                const QString id = request.value(QStringLiteral("id")).toString();
                const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
                if (!id.isEmpty() && id.size() <= 100 && (adbRequest || previewsRequest || !payload.isEmpty())) {
                    QTimer::singleShot(0, self.data(), [self, type, id, payload, adbRequest, previewsRequest, installPack] {
                        if (!self)
                            return;
                        if (adbRequest)
                            self->handleAdbRequest(type, id, payload);
                        else if (previewsRequest)
                            self->loadNativePartPreviews(id);
                        else if (type == QStringLiteral("export-blueprint"))
                            self->exportBlueprint(id, payload);
                        else
                            self->exportPack(id, payload, installPack);
                    });
                }
                return S_OK;
            });
        impl.webview->add_WebMessageReceived(messages.Get(), &token);

        ComPtr<ICoreWebView2_4> downloads;
        result = impl.webview->QueryInterface(interfaceId(L"{20d02d59-6df2-42dc-bd06-f98a694b1302}"),
            reinterpret_cast<void **>(downloads.GetAddressOf()));
        if (SUCCEEDED(result)) {
            const auto saving = callback<ICoreWebView2DownloadStartingEventHandler>(
                L"{efedc989-c396-41ca-83f7-07f845a55724}",
                [self](ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *args) {
                    ComPtr<ICoreWebView2Deferral> deferral;
                    if (!self || FAILED(args->GetDeferral(deferral.GetAddressOf())))
                        return S_OK;
                    args->put_Handled(TRUE);
                    const ComPtr<ICoreWebView2DownloadStartingEventArgs> retained(args);
                    // File dialogs run after the WebView2 callback returns.
                    QTimer::singleShot(0, QCoreApplication::instance(), [self, retained, deferral] {
                        ComPtr<ICoreWebView2DownloadOperation> operation;
                        if (!self || FAILED(retained->get_DownloadOperation(operation.GetAddressOf()))) {
                            retained->put_Cancel(TRUE);
                            deferral->Complete();
                            return;
                        }
                        const QString url = readString([&operation](auto text) { return operation->get_Uri(text); });
                        const auto report = [self, url](bool ok, const QString &message, bool canceled = false) {
                            if (self)
                                self->exportResult(QStringLiteral("editor-download-result"), url, ok, message, canceled);
                        };
                        const QString path = chooseDownloadPath(self.data(), retained.Get());
                        if (path.isEmpty()) {
                            retained->put_Cancel(TRUE);
                            report(false, {}, true);
                            deferral->Complete();
                            return;
                        }

                        const auto stateToken = std::make_shared<EventRegistrationToken>();
                        const auto watch = callback<ICoreWebView2StateChangedEventHandler>(
                            L"{81336594-7ede-4ba9-bf71-acf0a95b58dd}",
                            [report, stateToken](ICoreWebView2DownloadOperation *sender, IUnknown *) {
                                COREWEBVIEW2_DOWNLOAD_STATE state;
                                if (FAILED(sender->get_State(&state)) || state == COREWEBVIEW2_DOWNLOAD_STATE_IN_PROGRESS)
                                    return S_OK;

                                const ComPtr<ICoreWebView2DownloadOperation> finished(sender);
                                QTimer::singleShot(0, QCoreApplication::instance(), [finished, stateToken] {
                                    finished->remove_StateChanged(*stateToken);
                                });
                                COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON reason = COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_NONE;
                                if (state == COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED)
                                    sender->get_InterruptReason(&reason);
                                const bool ok = state == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED;
                                report(ok, ok ? QString() : tr("无法写入文件，请检查目标路径和权限。"),
                                       reason == COREWEBVIEW2_DOWNLOAD_INTERRUPT_REASON_USER_CANCELED);
                                return S_OK;
                            });
                        if (FAILED(retained->put_ResultFilePath(QDir::toNativeSeparators(path).toStdWString().c_str()))
                            || FAILED(operation->add_StateChanged(watch.Get(), stateToken.get()))) {
                            retained->put_Cancel(TRUE);
                            report(false, tr("无法开始保存文件。"));
                        }
                        deferral->Complete();
                    });
                    return S_OK;
                });
            downloads->add_DownloadStarting(saving.Get(), &token);
        }

        impl.status->hide();
        self->resizeSurface();
        impl.controller->put_IsVisible(TRUE);
        result = impl.webview->Navigate(origin);
        if (FAILED(result))
            self->showError(tr("无法打开内置编辑器。"), result);
        return S_OK;
    });

    const auto environmentReady = callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        L"{4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d}", [self, controllerReady](
            HRESULT status, ICoreWebView2Environment *environment) {
        if (!self)
            return S_OK;
        if (FAILED(status) || !environment) {
            self->showError(tr("无法启动 Microsoft Edge WebView2 运行时。"), status);
            return S_OK;
        }
        self->impl->environment = environment;
        const HRESULT result = environment->CreateCoreWebView2Controller(
            reinterpret_cast<HWND>(self->winId()), controllerReady.Get());
        if (FAILED(result))
            self->showError(tr("无法创建编辑器窗口。"), result);
        return S_OK;
    });

    const HRESULT result = create(nullptr, QDir::toNativeSeparators(directory).toStdWString().c_str(),
        nullptr, environmentReady.Get());
    if (FAILED(result))
        showError(tr("无法启动 Microsoft Edge WebView2 运行时。"), result);
}
