#ifndef NATIVEPARTTOOLS_H
#define NATIVEPARTTOOLS_H
#include "nativeparteditor.h"
#include <QJsonArray>
class QTreeWidget;
class QVBoxLayout;
class QHBoxLayout;
class QDoubleSpinBox;
class QComboBox;
class QToolButton;
class QGroupBox;
class QListWidget;

class NativePartTools final : public QObject {
public:
    using Selection = NativePartEditor::Selection;
    NativePartTools(NativePartEditor *editor, QVBoxLayout *parts, QVBoxLayout *inspector, QHBoxLayout *viewBar);
    void refresh();
    void clearPaste()
    {
        pasted.clear();
        pasteCount = 0;
    }
    void expandGroup(Selection &selection) const;
    void removeSelection();
    void addStation(const QPointF *local = nullptr);
    bool removeStation();
    bool reshape(QJsonObject &project, int row, const QPointF &where, bool showError);
    bool rotateBy(QJsonObject &project, double degrees) const;
    int station() const;
    void selectStation(int row);

private:
    NativePartEditor *e;
    QTreeWidget *tree;
    QListWidget *layers;
    QToolButton *scopeLayers, *renameComponent, *removeComponent;
    bool filteredLayers = false;
    QComboBox *point, *cap;
    QDoubleSpinBox *vx, *vy, *feather, *bend, *diameter;
    QGroupBox *shape;
    QToolButton *mirror, *front, *autoMirror;
    QByteArray pasted;
    int pasteCount = 0;
    QString lastPart;
    QJsonObject current() const;
    void add(const QString &kind);
    void group(bool dissolve);
    void flag(const QString &field);
    void rotate(double degrees);
    void rename(bool componentOnly = false);
    QByteArray copy() const;
    void paste(const QByteArray &text);
    void drop(const QString &type, const QString &id, const QString &destType, const QString &destId);
    void rebuildTree();
    void syncTree();
    void syncLayerScope();
    void syncPoint();
    void commitPart(const QJsonObject &part, const QString &description);

    void editMasks();
    void editMaterial();
    void layer(int direction);
    void setHidden(const QString &type, const QString &id, bool hidden);
    void setCollapsed(const QString &id, bool collapsed);
};
#endif
