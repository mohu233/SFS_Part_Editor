#ifndef NATIVEPARTEDITOR_H
#define NATIVEPARTEDITOR_H

#include <QJsonObject>
#include <QPointF>
#include <QSet>
#include <QWidget>

#include <memory>

class NativePartCanvas;
class NativePartTools;
class QUndoStack;

class NativePartEditor final : public QWidget
{
    Q_OBJECT

public:
    explicit NativePartEditor(QWidget *parent = nullptr);
    ~NativePartEditor() override;

    bool openProject(const QString &path, QString *error = nullptr);
    bool importImageDecal(const QString &path, QString *error = nullptr);
    bool importReference(const QString &path, QString *error = nullptr);
    bool importComponents(const QStringList &paths, QString *error = nullptr);
    void enableDraftRecovery(const QString &file = {});
    void setConnectionOverlay(const QJsonObject &overlay);
    QStringList selectedComponentIds() const;
    bool exportPng(const QString &path, double pixelsPerMeter, QString *error = nullptr) const;
    QJsonObject project() const;
    int selectedPartIndex() const { return m_selection.part; }
    bool applyExternalProject(const QJsonObject &project, const QString &description, QString *error = nullptr);
    QPoint viewportPoint(const QPointF &world) const;

signals:
    void projectChanged();
    void selectionChanged();

private:
    friend class NativePartCanvas;
    friend class NativePartTools;
    friend class ReferenceAssistant;
    struct Controls;
    struct Selection
    {
        int part = -1;
        int decal = -1;
        QSet<int> parts;
        QString node = {};
        QStringList components = {};
    };

    void resizeEvent(QResizeEvent *event) override;
    void buildControls();
    void refreshLists();
    void refreshProperties();
    void resetProject(const QJsonObject &project);
    void applyProject(const QJsonObject &project, const Selection &selection);
    void commitProject(const QJsonObject &project, const Selection &selection, const QString &description);
    void select(const Selection &selection);
    void addDecal(int partIndex, const QJsonObject &decal);
    void changeDecal(int direction);
    void changeValue(const QString &key, double value);
    void changeColor();
    void chooseProject();
    void chooseImage();
    void changeReference(const QString &key, double value);
    void refreshReference(const QJsonObject &reference);
    void saveDraft();
    void saveProject();
    void chooseExport();
    void useSelectionTool();
    QPointF canvasCenter() const;
    double snapStep() const;
    void fitIfNeeded(const QSet<int> &parts);
    static QRectF decalBounds(const QJsonObject &part);
    void setStatus(const QString &message);

    QJsonObject m_project;
    Selection m_selection;
    std::unique_ptr<Controls> m_controls;
    NativePartCanvas *m_canvas = nullptr;
    QUndoStack *m_history = nullptr;
    std::unique_ptr<NativePartTools> m_tools;
};

#endif
