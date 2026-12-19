#pragma once
#include <QCache>
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

class QNetworkAccessManager;
class QNetworkReply;
class QWidget;

struct BlueprintPicture {
    QImage image, mask;
    QString label;
    bool custom = false, native = false;
    bool hit(QPointF uv) const;
};

class BlueprintArtwork final : public QObject {
    Q_OBJECT
public:
    explicit BlueprintArtwork(QString directory = {}, quint16 previewPort = 18485);
    void setActive(bool active);
    void setOffline(bool enabled);
    bool acceptPreviews(const QByteArray &bytes);
    QString status() const;
    BlueprintPicture picture(const QJsonObject &entry, const QString &id, bool seriesOnly = false) const;
    static QImage loadImage(QByteArray bytes, const QString &suffix, QString *error);
    bool changePicture(const QString &key, const QImage &image, QString *error);
    bool exportLibrary(const QString &destination, QString *error = nullptr) const;
    bool importLibrary(const QString &source, int *added = nullptr, int *kept = nullptr, QString *error = nullptr);
    void showDialog(QWidget *parent, const QJsonArray &parts, const QJsonObject &selected);
signals:
    void changed();
private:
    void poll();
    QString base;
    QJsonObject custom, live, cached, offline;
    QString state, version, cacheVersion;
    const quint16 port;
    bool checked = false;
    bool useOffline = false, active = false;
    QTimer timer;
    QNetworkAccessManager *manager = nullptr;
    QNetworkReply *pending = nullptr;
    mutable QCache<QString, BlueprintPicture> decoded{48 * 1024};
};
