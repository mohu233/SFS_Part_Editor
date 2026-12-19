#pragma once
#include <functional>

class QJsonObject;
class NativePartEditor;
class QToolBar;
class QWidget;

void installModAdvanced(NativePartEditor *editor, QToolBar *toolbar,
                        std::function<void(QWidget *, const QJsonObject &, bool)> exportMotion = {});
