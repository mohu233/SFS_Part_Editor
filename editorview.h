#ifndef EDITORVIEW_H
#define EDITORVIEW_H

#include <QWidget>
#include <memory>

class QJsonObject;

class EditorView : public QWidget
{
public:
    explicit EditorView(QWidget *parent = nullptr);
    ~EditorView() override;

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    void start();
    void resizeSurface();
    void exportPack(const QString &id, const QJsonObject &request, bool installOnDevice);
    void exportBlueprint(const QString &id, const QJsonObject &payload);
    void exportResult(const QString &type, const QString &id, bool ok, const QString &message, bool canceled = false);
    void postWebResult(const QJsonObject &result);
    void loadNativePartPreviews(const QString &id);
    void handleAdbRequest(const QString &type, const QString &id, const QJsonObject &payload);
    void showError(const QString &text, long code = 0);
};

#endif
