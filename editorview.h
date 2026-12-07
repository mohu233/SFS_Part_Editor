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
    void exportSolarPack(const QString &id, const QJsonObject &payload);
    void solarPackResult(const QString &id, bool ok, const QString &message, bool canceled = false);
    void showError(const QString &text, long code = 0);
};

#endif
