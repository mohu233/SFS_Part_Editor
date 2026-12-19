#pragma once
class NativePartEditor;
class NativeBlueprintEditor;
class QMainWindow;
class QTabWidget;
void configureNativeAppearance();
void installNativeTools(QMainWindow *window, QTabWidget *tabs, NativePartEditor *mod,
                        NativeBlueprintEditor *bp);
