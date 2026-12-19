#ifndef NATIVEBLUEPRINTEDITOR_H
#define NATIVEBLUEPRINTEDITOR_H

#include <QJsonObject>
#include <QPointF>
#include <QWidget>

#include <memory>

class NativeBlueprintEditor final : public QWidget
{
    Q_OBJECT

public:
    explicit NativeBlueprintEditor(QWidget *parent = nullptr);
    ~NativeBlueprintEditor() override;

    bool openBlueprint(const QString &blueprintPath, const QString &versionPath = {}, QString *error = nullptr);
    bool exportBlueprint(const QString &parentFolder, QString *resultDir = nullptr, QString *error = nullptr) const;
    QJsonObject blueprint() const;
    QJsonObject devicePayload(QString *error = nullptr);
    QList<int> selectedPartIndices() const;
    void focusParts(const QList<int> &indices);
    void setConnectionOverlay(const QJsonObject &overlay);
    QPoint viewportPoint(const QPointF &world) const;

signals:
    void blueprintChanged();
    void selectionChanged();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    struct Ui;
    std::unique_ptr<Ui> m_ui;
};

#endif
