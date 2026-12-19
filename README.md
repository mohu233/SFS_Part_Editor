# SFS Part Editor

用于《航天模拟器》零件制作和蓝图编辑的 Windows Qt Widgets 编辑器。主工程使用 C++ 和信号槽，界面与运行资源不依赖网页、JavaScript 或 WebView2。

## 版本与回退

原生版 12.19.16 在 `qt-native-12.19.16` 分支上开发。上一版 [v12.15.10](https://github.com/mohu233/SFS_Part_Editor/tree/v12.15.10) 对应提交 `69e3c96`，使用 WebView2。

如需回退，先将正在编辑的工程和蓝图另存到新位置，再关闭新版并启动上一版。切换程序版本不会恢复已覆盖的工程文件。建议用副本验证跨版本兼容性。

如需从源码恢复，可在仓库根目录运行以下命令。Git 会把上一版放在单独目录，当前分支和本地修改会留在原处。

```powershell
git fetch origin tag v12.15.10
git worktree add --detach ../SFS_Part_Editor_12.15.10_source v12.15.10
```

用 Qt Creator 打开新目录下的 `untitled5.pro`，为旧版指定独立构建目录。启动旧版需要 Microsoft Edge WebView2 Runtime。

## AI 辅助编辑预研

[MCP 接入方案与原型验证](docs/mcp-integration.md) 介绍了如何让 AI 读取选区、预演修改，并由 Qt 检查联动影响、展示差异和管理撤销。独立只读原型已通过验证，正式编辑器尚未接入 MCP。

## 工程文件

零件和装配工程使用 `.sfsproj`，保留原有的工程 JSON 数据结构。编辑器也可以打开旧版 `.sfs-texture.json` 和 `.json` 工程。游戏存档继续通过 `Blueprint.txt` 和 `Version.txt` 打开和导出。

新建、重置或成功打开工程后，撤销和重做记录从当前工程开始。取消选择、文件读取失败或解析失败会保留原工程和编辑历史。

在 Windows 上，可用原生版注册当前用户的工程文件图标和双击打开方式。将程序移到其他位置后，从新位置重新运行注册命令。

```powershell
Start-Process -FilePath .\build\native\bin\SFS-Texture-Editor-Native.exe -ArgumentList '--register-project-files' -Wait
```

使用 `--unregister-project-files` 移除该程序的注册。

## MOD 制作

使用装配树管理油箱、管路、面片、整流罩及它们的镜像和分组。可编辑截面、材质、贴花、参考底图、连接边、吸附点和游戏模块。铰链与动作组可预览运动并导出动画包，回收装置可设置船体、抓钩与拦阻索参数。整张装配图、单独图形和所选装配可分别导出。侧栏宽度及折叠状态保存在本机，草稿与已保存工程分开存储。

## 改文件

在顶栏切到「改文件」，打开游戏存档中的 `Blueprint.txt`，或新建火箭并从零件库添加部件。两个桌面版本都会自动读取同目录的 `Version.txt`，手动指定的版本文件优先。只有未指定且同目录没有版本文件时才使用默认值 `1.7.00.0`。版本文件无法读取或格式无效时，编辑器会提示错误并保留当前蓝图。在独立浏览器中使用网页时，需手动同时选择两个文件才能读取原版本。

选中零件后可拖动或输入位置、角度和缩放倍率，也可以在参数面板、零件 JSON 或蓝图 JSON 中编辑游戏字段和分级。

零件库和画布可以使用 Steam 版游戏零件选择器的预览。装有 `NativePartPreviews` 的游戏进入建造界面后，编辑器会按零件和变体读取预览，并保存到本机供离线使用。图片面板可查看来源，也可按预设或游戏零件 ID 选择自己的 PNG、JPEG 或 WebP。

「导出存档」会生成含 `Blueprint.txt` 和 `Version.txt` 的新文件夹。将该文件夹放入游戏的 `Saving/Blueprints` 后，即可在游戏的蓝图列表中打开。蓝图中引用的 MOD 零件由游戏内已安装的零件包提供。

「安装蓝图到手机」可用内置 ADB 将当前蓝图直接存入 Android 版 SFS 的蓝图目录。先在手机的开发者选项开启 USB 调试，用支持数据传输的线连接 Windows 并在手机上确认调试授权。回到编辑器刷新设备，选中目标手机，再点击安装。同名蓝图会以编号命名。

## 原生编辑器构建

在 Qt Creator 打开 `untitled5.pro`，默认生成 `SFS-Texture-Editor.exe`。兼容入口 `native-editor.pro` 生成 `SFS-Texture-Editor-Native.exe`。两者使用同一份 `native-app.pri`，界面、图形和编辑命令均在 Qt Widgets 与 C++ 中运行。工程文件图标仍为 Windows 资源 ID 102。

在 Windows x64 使用同一套 Qt 6 MinGW 64 位工具链的 `qmake`、`mingw32-make` 和 `windeployqt`。发布后导入 WebP 需要 Qt Image Formats 中的 qwebp 插件。Qt 6.9.3 发布套件已包含该插件。

### 可选的 Android 工具

将 Windows Platform-Tools 的 `adb.exe`、`AdbWinApi.dll`、`AdbWinUsbApi.dll`、`libwinpthread-1.dll` 和 `NOTICE.txt` 放到 `third_party/android-platform-tools/` 中后重新运行 qmake，可以内置 ADB。安装时需授权手机并选择目标设备。

导出 Android `.pack` 时，C++ 生成贴图、动画帧、碰撞体及游戏参数，再由原有的独立 Python / UnityPy 导出器写入游戏资源包。构建导出器需要 Python 3.10 x64。可在仓库根目录的 PowerShell 中运行下列命令。qmake 在检测到导出器后会将它部署到主程序目录。

```powershell
py -3.10 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r sfs_export/requirements.txt
.\.venv\Scripts\python.exe -m PyInstaller --noconfirm --distpath sfs_export/bin --workpath build/exporter sfs_export/SFS-Solar-Pack-Exporter.spec
```

### 构建和部署

```powershell
New-Item -ItemType Directory -Force build/native | Out-Null
Push-Location build/native
try {
    qmake ../../native-editor.pro "CONFIG+=release"
    if ($LASTEXITCODE) { throw "qmake 失败" }
    mingw32-make -j4 release
    if ($LASTEXITCODE) { throw "编译失败" }
} finally { Pop-Location }
windeployqt --release --include-plugins "qico,qjpeg,qwebp" build/native/bin/SFS-Texture-Editor-Native.exe
```

启动程序可传入工程路径、Blueprint.txt 或存档文件夹。使用 `--blueprint` 将其他文件名作为蓝图打开，使用 `--version-file` 指定版本文件。旧版自定义图库可用独立工具一次性导出，在「改文件 → 零件图片 → 导入图库」中导入。详见[图库迁移说明](tools/legacy-art-export/README.md)。

## 后台回归测试

在已配置 Qt 和 MinGW 的 PowerShell 中从项目根目录运行。脚本使用 `offscreen` 平台插件并隐藏构建和测试进程，不连接真实设备。各套测试将日志保存在 `build/regression/<工程名>/`。带 `-RequireExporter` 时要求实际生成游戏包且没有跳过项。

```powershell
python tests/check_native_resources.py build/native/Makefile.Release
if ($LASTEXITCODE) { throw "资源检查失败" }
.\tests\run-native-tests.ps1 -RequireExporter
```

若未构建 Android 导出器，可以去掉 `-RequireExporter`，此时依赖导出器的测试会标明跳过。测试只读取原版生成的固定样本。蓝图存档按字节核对，装配和打包测试对比结构与数值，PNG 和皮肤测试单独检查尺寸、透明度及预乘 RGBA 误差。详见[模块对照和验证范围](docs/native-migration.md)。

## 资源

- `editor/` 保存原生编辑器所用的游戏贴图、尾焰图片和 JSON 数据。
- `sfs_export/` 保存 Android 零件包导出器、模板和效果资源。
- 游戏素材版权归各自权利人所有。
