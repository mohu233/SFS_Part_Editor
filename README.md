# SFS Part Editor

用于《航天模拟器》零件制作的 Windows Qt 编辑器。可以在蓝图网格上绘制和组合零件、编辑贴花及连接边、预览铰链动画，并导出纹理和 Android `.pack`。

## 改文件

在顶栏切到「改文件」，打开游戏存档中的 `Blueprint.txt`，或新建火箭并从零件库添加部件。打开时可以同时选择 `Version.txt`，以保留原有游戏版本号。选中零件后可拖动或输入位置、角度和缩放倍率，也可以在参数面板、零件 JSON 或蓝图 JSON 中编辑游戏字段和分级。

零件库和画布使用 Steam 版游戏零件选择器的预览。装有 `NativePartPreviews` 的游戏进入建造界面后，编辑器会按零件和变体读取预览，并保存到本机供离线使用。图片面板可查看来源，也可按预设或游戏零件 ID 选择自己的 PNG、JPEG 或 WebP。

「导出存档」会生成含 `Blueprint.txt` 和 `Version.txt` 的新文件夹。将该文件夹放入游戏的 `Saving/Blueprints` 后，即可在游戏的蓝图列表中打开。蓝图中引用的 MOD 零件由游戏内已安装的零件包提供。

「安装到手机」可用内置 ADB 将当前蓝图直接存入 Android 版 SFS 的蓝图目录。先在手机的开发者选项开启 USB 调试，用支持数据传输的线连接 Windows 并在手机上确认调试授权。回到编辑器刷新设备，选中目标手机，再点击安装。同名蓝图会以编号命名。

## 构建

需要 Windows x64、Qt 6.9 的 MinGW 64 位工具链、Microsoft Edge WebView2 Runtime 和 Python 3.10 x64。在 PowerShell 中从仓库根目录运行以下命令，确保 `qmake` 和 `mingw32-make` 来自同一个 Qt 工具链。

若要在自行构建的 EXE 中内置 ADB，将 Windows Platform-Tools 包里的 `adb.exe`、`AdbWinApi.dll`、`AdbWinUsbApi.dll`、`libwinpthread-1.dll` 和 `NOTICE.txt` 放入 `third_party/android-platform-tools/`，再运行 qmake。 [Android SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools)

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
