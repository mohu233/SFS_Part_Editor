# SFS Part Editor

用于《航天模拟器》零件制作的 Windows Qt 编辑器。可以在蓝图网格上绘制和组合零件、编辑贴花及连接边、预览铰链动画，并导出纹理和 Android `.pack`。

## 构建

需要 Windows x64、Qt 6.9 的 MinGW 64 位工具链、Microsoft Edge WebView2 Runtime 和 Python 3.10 x64。在 PowerShell 中从仓库根目录运行以下命令，确保 `qmake` 和 `mingw32-make` 来自同一个 Qt 工具链。

```powershell
py -3.10 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r sfs_export/requirements.txt
.\.venv\Scripts\python.exe -m PyInstaller --noconfirm --distpath sfs_export/bin --workpath build/exporter sfs_export/SFS-Solar-Pack-Exporter.spec

New-Item -ItemType Directory -Force build/qt | Out-Null
Push-Location build/qt
qmake ../../untitled5.pro "CONFIG+=release"
mingw32-make -j4
Pop-Location
```

编辑器位于 `build/qt/bin/SFS-Texture-Editor.exe`。Qt 构建会把 WebView2 Loader 和已生成的 `SFS-Solar-Pack-Exporter.exe` 复制到同一个目录。需要一起部署 Qt 运行库时，在仓库根目录执行 `windeployqt --release build/qt/bin/SFS-Texture-Editor.exe`。

## 资源

- `editor/` 包含蓝图编辑器和随项目加载的贴图。
- `sfs_export/` 包含 Android 零件包导出器、模板和效果资源。
- Microsoft WebView2 SDK 的许可及第三方声明位于 `third_party/webview2/`。游戏素材版权归各自权利人所有。
