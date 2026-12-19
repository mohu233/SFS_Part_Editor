#ifndef NATIVEBLUEPRINTDOCUMENT_H
#define NATIVEBLUEPRINTDOCUMENT_H

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QString>

#include <memory>

class NativeBlueprintDocument
{
public:
    NativeBlueprintDocument();

    static bool parse(const QByteArray &bytes, NativeBlueprintDocument *out, QString *error = nullptr);
    bool hasBom() const;
    QJsonObject data() const;
    qsizetype partCount() const;
    QJsonArray parts() const;
    QJsonArray stages() const;
    QJsonObject part(int index) const;
    QByteArray serialize(bool pretty = true, bool preserveBom = true) const;
    QByteArray serializePart(int index, bool pretty = true) const;

    static QJsonObject catalogPart(const QJsonObject &entry, QString *error = nullptr);
    bool addCatalogPart(const QJsonObject &entry, const QPointF &position, int *added = nullptr,
                        QString *error = nullptr);
    bool appendSerializedParts(const QList<QByteArray> &parts, const QPointF &offset,
                               QList<int> *added = nullptr, QString *error = nullptr);
    bool duplicateParts(const QList<int> &indices, QList<int> *added = nullptr, QString *error = nullptr);
    bool removeParts(const QList<int> &indices, QList<int> *oldToNew = nullptr, QString *error = nullptr);
    bool mirrorParts(const QList<int> &indices, double axis, bool duplicate, QList<int> *selection = nullptr,
                     QString *error = nullptr);

    static QJsonObject partTransform(const QJsonObject &part);
    bool setPartTransform(int index, const QJsonObject &changes, QString *error = nullptr);
    bool translateParts(const QList<int> &indices, const QPointF &delta, QString *error = nullptr);
    bool setPartParameter(int index, const QString &group, const QString &key, const QJsonValue &value,
                          QString *error = nullptr);
    bool setSkin(int index, const QJsonObject &values, QString *error = nullptr);
    bool replacePart(int index, const QByteArray &bytes, QString *error = nullptr);
    bool setInteriorView(bool enabled);
    bool setInterstageGeometry(int index, double height, double widthBottom);

    int addStage(const QList<int> &indices = {}, QString *error = nullptr);
    bool removeStage(int index, QString *error = nullptr);
    bool moveStage(int from, int to, QString *error = nullptr);
    bool addStageParts(int stage, const QList<int> &indices, QString *error = nullptr);
    bool removeStageParts(int stage, const QList<qint64> &indices, QString *error = nullptr);

    bool operator==(const NativeBlueprintDocument &other) const;
    bool operator!=(const NativeBlueprintDocument &other) const { return !(*this == other); }

private:
    struct Storage;
    std::shared_ptr<Storage> m_storage;

    Storage &edit();
};

#endif
