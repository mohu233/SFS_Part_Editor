#pragma once

#include <QColor>
#include <QIcon>

class QGroupBox;
class QSettings;
class QTabWidget;
class QWidget;

namespace NativeUi {
QIcon icon(const QString &name, const QColor &color = QColor("#abc0d1"));
QString editorStyle();
QWidget *identity(QTabWidget *tabs);
void installSection(QGroupBox *section, QSettings *settings);
}
