# 迁移旧版自定义零件图片

仅当旧版 WebView2 编辑器里有需要保留的自定义图片时，才需要运行一次导出器。已经存在的 Steam 预览缓存和 Cratior 离线图片由 Qt 编辑器直接读取。

## 使用

1. 关闭旧版编辑器，在原 Windows 用户下运行 `D:/SFS_Part_Editor_WebView2_Reference/legacy-art-export/bin/SFS-Legacy-Art-Export.exe`。如果原版曾通过 `SFS_EDITOR_PROFILE_DIR` 指定配置目录，导出时沿用该目录。
2. 点击“导出图片备份”，将 `sfs-blueprint-art.json` 保存到图库目录之外。没有旧图片时会显示提示。
3. 打开 Qt 编辑器，依次选择“改文件 → 零件图片 → 导入图库”并选择备份。导入完成后会显示新增和保留的数量。遇到同名键时保留本机现有图片。
4. 以后可在相同窗口使用“备份图库”导出 Qt 版自定义图片。

导出器只读取旧版专用 IndexedDB 数据库 `sfs-blueprint-preview-art` 中的 `previews` 对象仓库。备份保留系列、预设对应关系及 PNG 原始字节。Qt 导入前会校验备份版本、键、Base64、尺寸、图片解码和总容量，失败时保留原图库。图库最多保存 32 MiB 图片，每幅最多 640 × 640 像素。备份 JSON 不能超过 48 MiB。

## 单独构建

迁移程序使用旧版 WebView2 外壳，需要 Windows、Microsoft Edge WebView2 运行时、Qt 6.9.3 MinGW 和独立备份中的旧版外壳源文件。原生编辑器不依赖该程序。

迁移页和构建文件仅随本机的 `D:/SFS_Part_Editor_WebView2_Reference/legacy-art-export/legacy-export-source.zip` 提供，不纳入原生项目。清理构建目录前，请把该压缩包或导出器的完整 `bin` 目录复制到其他位置。单独检出原生工程不会包含迁移页。

将压缩包解压到独立源码目录，在配置好 Qt 和 MinGW 的 PowerShell 中从一个空构建目录执行以下命令。将参数中的路径替换为实际源码位置。

```powershell
qmake "D:/SFS_Part_Editor_WebView2_Reference/legacy-art-export/export.pro" "SFS_EDITOR_ROOT=D:/SFS_Part_Editor_WebView2_Reference" CONFIG+=release
mingw32-make -j3
windeployqt --release --no-opengl-sw --no-translations .\bin\SFS-Legacy-Art-Export.exe
```

将 `bin` 目录整体保留，其中包括 `WebView2Loader.dll`、Qt 和 MinGW 运行库。导出器只需在旧图库所在计算机上运行。

## 开发验证

`native-visual-test.pro` 可直接运行。默认用原版的 1,425 条皮肤选择及图层描述摘要检验兼容性，也会在临时目录中测试图库的合并、无效输入和写入冲突。

在本机保留的回归数据上运行下面的 PowerShell 命令，可以额外检查 WebView2 临时配置中的两张迁移样图、每一行皮肤描述及九张渲染图。请使用这里的测试备份，不要传入用户图库。图像对照采用 512 × 360 像素、每米 64 像素的画布，预乘 RGBA 图像中任一版本有可见像素的位置计入比较。每个样例的通道平均绝对差应低于 1，通道范围为 0 到 255。

```powershell
$root = 'D:/SFS_Part_Editor'
$env:SFS_TEST_LEGACY_ART = "$root/tests/reference/blueprint/fixture-art.json"
$env:SFS_TEST_SKIN_REFERENCE = "$root/tests/reference/blueprint/skin-reference.txt"
$env:SFS_TEST_SKIN_PIXELS = "$root/tests/reference/blueprint/skin-pixels.json"
& "$root/tests/run-native-tests.ps1" -Suite native-visual-test
```
