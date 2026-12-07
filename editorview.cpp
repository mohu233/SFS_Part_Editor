#include "editorview.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QLabel>
#include <QLibrary>
#include <QMimeDatabase>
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

    QFile asset(QLatin1String(resourcePrefix) + path);
    const bool found = editorUrl(address) && method == QStringLiteral("GET")
        && asset.open(QIODevice::ReadOnly);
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

void saveDownload(QWidget *parent, ICoreWebView2DownloadStartingEventArgs *args)
{
    const QString proposed = readString([args](auto text) { return args->get_ResultFilePath(text); });
    const QString suffix = QFileInfo(proposed).suffix().toLower();
    const QString filter = suffix == QStringLiteral("png") ? QObject::tr("PNG 图像 (*.png)")
        : suffix == QStringLiteral("json") ? QObject::tr("JSON 文件 (*.json)")
        : QObject::tr("所有文件 (*)");
    const QString path = QFileDialog::getSaveFileName(parent, QObject::tr("保存文件"),
        proposed, filter);
    if (path.isEmpty())
        args->put_Cancel(TRUE);
    else
        args->put_ResultFilePath(QDir::toNativeSeparators(path).toStdWString().c_str());
}
}

struct EditorView::Impl
{
    bool started = false;
    bool exportingSolar = false;
    QLabel *status = nullptr;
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

void EditorView::solarPackResult(const QString &id, bool ok, const QString &message, bool canceled)
{
    if (!impl->webview)
        return;
    const QJsonDocument result(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("solar-pack-result")},
        {QStringLiteral("id"), id},
        {QStringLiteral("ok"), ok},
        {QStringLiteral("canceled"), canceled},
        {QStringLiteral("message"), message},
    });
    impl->webview->PostWebMessageAsJson(QString::fromUtf8(result.toJson(QJsonDocument::Compact))
        .toStdWString().c_str());
}

void EditorView::exportSolarPack(const QString &id, const QJsonObject &payload)
{
    if (impl->exportingSolar) {
        solarPackResult(id, false, tr("正在导出另一份零件包。"));
        return;
    }
    const QString exporter = QCoreApplication::applicationDirPath()
        + QStringLiteral("/SFS-Solar-Pack-Exporter.exe");
    if (!QFileInfo::exists(exporter)) {
        solarPackResult(id, false, tr("找不到随 Qt 编辑器部署的 SFS 零件包导出器。"));
        return;
    }

    const QByteArray serialized = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (serialized.size() > 48 * 1024 * 1024) {
        solarPackResult(id, false, tr("动画和贴图文件过大，请降低 PNG 导出密度。"));
        return;
    }

    impl->exportingSolar = true;
    QString name = payload.value(QStringLiteral("name")).toString().trimmed();
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    if (name.isEmpty())
        name = QStringLiteral("SolarWing");
    QString path = QFileDialog::getSaveFileName(this, tr("导出 SFS Android 零件包"),
        QDir(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation))
            .filePath(name + QStringLiteral("-Android.pack")),
        tr("SFS 零件包 (*.pack)"));
    if (path.isEmpty()) {
        impl->exportingSolar = false;
        solarPackResult(id, false, QString(), true);
        return;
    }
    if (!path.endsWith(QStringLiteral(".pack"), Qt::CaseInsensitive))
        path += QStringLiteral(".pack");

    const auto work = std::make_shared<QTemporaryDir>();
    const QString input = work->filePath(QStringLiteral("part-export.json"));
    QFile json(input);
    if (!work->isValid() || !json.open(QIODevice::WriteOnly) || json.write(serialized) != serialized.size() ||
        !json.flush()) {
        impl->exportingSolar = false;
        solarPackResult(id, false, tr("无法写入临时零件包数据。"));
        return;
    }
    json.close();

    auto *process = new QProcess(this);
    const auto finish = [this, process, work, id](bool ok, const QString &message) {
        impl->exportingSolar = false;
        solarPackResult(id, ok, message);
        process->deleteLater();
    };
    connect(process, &QProcess::finished, this, [this, process, path, finish](int code, QProcess::ExitStatus status) {
        const bool ok = status == QProcess::NormalExit && code == 0 && QFileInfo(path).size() > 0;
        const QString detail = QString::fromUtf8(process->readAllStandardError()).trimmed();
        finish(ok, ok ? tr("已导出 %1").arg(QFileInfo(path).fileName())
                      : detail.isEmpty() ? tr("SFS 零件包导出失败。") : detail);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false, tr("无法启动 SFS 导出器。\n%1").arg(process->errorString()));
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
                if (request.value(QStringLiteral("type")).toString() != QStringLiteral("export-solar-pack"))
                    return S_OK;
                const QString id = request.value(QStringLiteral("id")).toString();
                const QJsonObject payload = request.value(QStringLiteral("payload")).toObject();
                if (!id.isEmpty() && !payload.isEmpty()) {
                    QTimer::singleShot(0, self.data(), [self, id, payload] {
                        if (self)
                            self->exportSolarPack(id, payload);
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
                        if (self)
                            saveDownload(self.data(), retained.Get());
                        else
                            retained->put_Cancel(TRUE);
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
