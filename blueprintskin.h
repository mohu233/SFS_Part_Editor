#pragma once
#include "blueprintartwork.h"
#include "blueprintinterstages.h"
#include <QPainterPath>
#include <QWidget>

class QComboBox;
class QLabel;
class QPushButton;

struct BlueprintLook {
    struct Layer {
        QTransform transform;
        QPainterPath path;
        QColor fill;
        QJsonObject project;
        double opacity = 1;
        double density = 96;
    };
    BlueprintPicture thumbnail;
    QList<Layer> layers, foreground;
    bool hideThumbnail = false;
    double ringWidth = 0;
    static BlueprintLook prepare(const QJsonObject &part, const QJsonObject &entry,
                                 const BlueprintArtwork &art, bool interior,
                                 const BlueprintInterstages::Geometry *geometry);
    bool draw(QPainter &painter, const QSizeF &size, const QPointF &pivot, bool front) const;
};

class BlueprintSkinPanel final : public QWidget {
    Q_OBJECT
public:
    explicit BlueprintSkinPanel(QWidget *parent = nullptr);
    void display(const QJsonObject &part, const BlueprintArtwork &art);
    bool handles(const QString &field) const;
signals:
    void edited(const QJsonObject &changes);
private:
    QComboBox *color, *shape;
    QLabel *shadow, *note;
    QPushButton *reset;
    QJsonObject defaults;
};
