#include "referencesession.h"

#include <QBuffer>
#include <QDir>
#include <QImage>
#include <QTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

namespace {
constexpr int maxRequest = 32768;
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QJsonObject failure(const QString &code, const QString &message)
{
    return {{"ok", false}, {"code", code}, {"message", message}};
}
}

QString ReferenceSession::fileName()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/reference-mcp.json";
}

ReferenceSession::ReferenceSession(QObject *parent) : QObject(parent)
{
    server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = server.nextPendingConnection()) {
            if (server.findChildren<QLocalSocket *>().size() > 5) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            socket->setReadBufferSize(maxRequest + 1);
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(15000, socket, [socket] { socket->abort(); });
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] { receive(socket); });
            receive(socket);
        }
    });
}

ReferenceSession::~ReferenceSession() { stop(); }

void ReferenceSession::stop()
{
    server.close();
    for (auto *socket : server.findChildren<QLocalSocket *>())
        socket->abort();
    if (lock && lock->isLocked())
        QFile::remove(fileName());
    lock.reset();
    token.clear();
    scope.clear();
    preview = {};
    payload = {};
}

bool ReferenceSession::start(const QImage &image, const QJsonObject &reference, Preview callback, QString *error)
{
    stop();
    // Copy pixels only. Source path, EXIF, comments and the rest of the project stay local.
    const QImage pixels(image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format());
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !pixels.save(&buffer, "PNG")) {
        *error = tr("无法生成底图预览。");
        return false;
    }

    const auto file = fileName();
    lock = std::make_unique<QLockFile>(file + ".lock");
    lock->setStaleLockTime(0);
    if (!QDir().mkpath(QFileInfo(file).absolutePath()) || !lock->tryLock()) {
        *error = tr("无法创建会话，请检查本机目录权限或关闭另一个窗口的底图共享。");
        return false;
    }
    const QString pipe = "sfs-ref-" + uuid();
    token = uuid() + "-" + uuid();
    const auto pairing = QJsonDocument(QJsonObject{{"pipe", pipe}, {"token", token}}).toJson(QJsonDocument::Compact);
    QSaveFile out(file);
    if (!server.listen(pipe) || !out.open(QIODevice::WriteOnly)
        || out.write(pairing) != pairing.size() || !out.commit()) {
        stop();
        *error = tr("无法启动本机 MCP 通道。");
        return false;
    }
    payload = {{"ok", true}, {"width_px", image.width()}, {"height_px", image.height()},
               {"width_m", reference["width"]}, {"height_m", reference["height"]},
               {"rotation_deg", reference["rotation"].toDouble()}, {"image_png", QString::fromLatin1(bytes.toBase64())}};
    preview = std::move(callback);
    deadline = QDeadlineTimer(600000);
    return true;
}

void ReferenceSession::receive(QLocalSocket *socket)
{
    if (socket->property("replied").toBool() ||
        (!socket->canReadLine() && socket->bytesAvailable() <= maxRequest))
        return;
    socket->setProperty("replied", true);
    const auto line = socket->read(maxRequest + 1);
    const auto reply = line.size() > maxRequest || !line.endsWith('\n') || line.count('\n') != 1
        ? failure("BAD_REQUEST", tr("仅支持一行、最多 32 KiB 的请求。"))
        : request(QJsonDocument::fromJson(line).object());
    socket->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
    socket->disconnectFromServer(); // Qt flushes pending writes before closing the pipe.
}

QJsonObject ReferenceSession::request(const QJsonObject &input)
{
    if (token.isEmpty() || deadline.hasExpired() || input["token"].toString() != token)
        return failure("UNAUTHORIZED", tr("请重新在编辑器中授权本次底图。"));
    if (!preview)
        return failure("PREVIEW_PENDING", tr("已有预览，请先在编辑器审核。"));
    if (input["op"] == "get_reference" && input.size() == 2) {
        if (scope.isEmpty())
            scope = uuid();
        auto result = payload;
        result["scope"] = scope;
        return result;
    }
    if (input["op"] != "preview" || !input["parts"].isArray() || input.size() != 4)
        return failure("BAD_REQUEST", tr("仅支持读取参考图和预览零件。"));
    if (scope.isEmpty() || input["scope"].toString() != scope)
        return failure("STALE_SCOPE", tr("请先读取本次参考图。"));
    const auto parts = input["parts"].toArray();
    QString error;
    if (!preview(parts, &error))
        return failure("INVALID_PARTS", error);
    preview = {};
    payload = {};
    return {{"ok", true}, {"status", "preview_only"}, {"count", parts.size()}};
}
