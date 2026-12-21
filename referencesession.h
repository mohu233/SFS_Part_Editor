#pragma once

#include <QJsonObject>
#include <QLocalServer>
#include <QLockFile>
#include <QDeadlineTimer>
#include <functional>
#include <memory>

class QImage;

// One opt-in, short-lived exchange with the user's local MCP bridge.
class ReferenceSession final : public QObject
{
public:
    using Preview = std::function<bool(const QJsonArray &, QString *)>;
    explicit ReferenceSession(QObject *parent);
    ~ReferenceSession() override;
    bool start(const QImage &image, const QJsonObject &reference, Preview preview, QString *error);
    void stop();
    static QString fileName();

private:
    void receive(QLocalSocket *socket);
    QJsonObject request(const QJsonObject &input);

    QLocalServer server;
    std::unique_ptr<QLockFile> lock;
    QString token, scope;
    QJsonObject payload;
    Preview preview;
    QDeadlineTimer deadline;
};
