# Qt 原生迁移与验证范围

在 Qt Creator 打开 `untitled5.pro`。它与 `native-editor.pro` 共用 `native-app.pri`，只有可执行文件名不同。发布程序不加载 HTML、CSS、JavaScript，也不需要 WebView2 或 Node。已有工程保持 JSON 结构，蓝图存档保留原始数字和版本文本。

## 原版 32 个模块的去向

表格按功能列出入口。关联到原生实现表示该功能有对应的代码和操作路径，测试范围以文末说明为准。

| 原模块 | C++ 实现 | 检查内容 |
|---|---|---|
| app | nativepartmain、nativeparteditor、nativeextras、nativepack | 工程、工作区、导出、草稿和安装 |
| project | nativepartproject、nativeparttools | 旧文件、规范化、装配引用和合并 |
| renderer | nativepartrenderer、nativepackartwork | 贴花、材质、镜像、PNG 和游戏贴图 |
| canvas-editor | nativeparteditor、nativeparttools | 框选、拖动、截面、画笔、测量和底图 |
| assembly-list | nativeparttools | 层级、图层、文件夹、隐藏和重排 |
| mod-dock-panels | nativeextras、nativeparteditor | 侧栏折叠、宽度和停靠面板 |
| game-modules | nativepartproject、nativepack | 模块参数、默认值和世界坐标转换 |
| game-module-panel | modadvanced | 游戏参数、激活区、喷口和分组 |
| attachment-panel | modadvanced、nativeconnections | 吸附点、连接边和对接边 |
| connection-diagnostics | nativeconnections | 装配间隙、法线、投影和建造碰撞体 |
| connection-diagnostics-panel | nativeextras、nativeparteditor | 可见装配、选择、交换和画布叠加 |
| action-group-panel | modadvanced、modmotion | 步骤编排、同步和动作分组 |
| hinge-sequence | modadvanced、modmotion | 铰链和运动步骤 |
| solar-model | modmotion、nativepackartwork | 关键帧、父子变换、镜像、动画烘焙 |
| solar-editor | modadvanced、nativeextras、nativepack | 运动预览、独立动画打包和主体选项 |
| solar-extrusion | nativeextrusion | 透明度边界、轮廓分段和侧面颜色 |
| recovery-cable | modrecovery | 拦阻索运动、受力和回收试验 |
| recovery-panel | modadvanced、modrecovery | 回收参数、试验和预览 |
| recovery-setup | modrecovery | 船体、锚点和抓钩配置 |
| blueprint-editor | nativeblueprinteditor、blueprintfiles | 打开、拖放、编辑、导出和历史 |
| blueprint-model | nativeblueprintdocument、blueprintcatalog | 目录、变换、原始数字和扩展字段 |
| blueprint-canvas | nativeblueprinteditor、blueprintskin | 视图、框选、移动和叠加绘制 |
| blueprint-stages-panel | nativeblueprinteditor、nativeblueprintdocument | 分级选择、成员和索引修正 |
| blueprint-art-dialog | blueprintartwork、nativeblueprinteditor | 图片替换、备份与导入 |
| blueprint-art-store | blueprintartwork | 本地图库、离线缓存和游戏预览服务 |
| blueprint-native-stack | blueprintskin | 级间分离器和整流罩内外层 |
| blueprint-interstages | blueprintinterstages | 级间尺寸及存档导出 |
| blueprint-skin-panel | blueprintskin、nativeblueprintdocument | 颜色、形状、阴影和撤销 |
| blueprint-skin-renderer | blueprintskin、nativepartrenderer | 贴图、填色、轮廓和缺图回退 |
| blueprint-connection-diagnostics | nativeconnections | 连接阈值、独立组与不完整数据 |
| blueprint-connection-panel | nativeextras、nativeblueprinteditor | 报告、定位、覆盖层和选区更新 |
| blueprint-adb | nativeextras、adbblueprint | 设备选择、授权状态、安装与失败提示 |

## 复测

运行 `tests/run-native-tests.ps1 -RequireExporter`。脚本会隐藏进程并设置 Qt 的 `offscreen` 平台插件。可加 `-Suite native-tools-test` 单独检查打包。后台运行可能出现平台插件不支持窗口置前或尺寸提示的警告，判断结果请检查每套的退出码和 `results.txt`。

| 工程 | 数据和断言 |
|---|---|
| native-editor-test | 原版旧工程、图层操作、画布事件、复制、分组合并、参考图和 PNG |
| native-model-test | 原版导入成功和失败样例、游戏参数、边界值、失联引用和扩展数据 |
| native-blueprint-test | 同一蓝图编辑后的文件内容、撤销重做、分级、镜像和版本文件 |
| native-visual-test | 1,425 行皮肤描述、9 张原版渲染样本、旧图库迁移、模拟 HTTP 预览服务、拖放和快捷键 |
| modadvanced-test | 游戏模块编辑、动作、铰链、回收、侧面预览和草稿导出回调 |
| native-tools-test | 22 组蓝图诊断、5 组装配诊断、60 组挤出、10 组原版打包参数，实际写出 10 个装配包和 4 个独立动画包 |
| native-integration-test | 同一窗口切换工作区、展开与折叠面板、装配诊断、模拟设备授权和安装、运行时资源枚举 |

原版样本存放在 `tests/reference/`。打包对照逐字段核对数值，图片字段要求可以解码，未把 PNG 压缩字节相同当作判断条件。实际游戏包还会解析 JSON 封装，校验 AndroidBuild 解码后含 UnityFS 文件头。导出器仍使用项目原有的 Python / UnityPy 实现。

## 验证边界

- Steam 预览使用本机测试 HTTP 服务。安装对话框使用模拟设备，测试不会写入用户手机。真实 Steam 游戏、实体手机安装和游戏内加载需在对应设备上验收。
- 原生界面沿用编辑器操作语义。Qt 控件排布及光栅化与浏览器存在差异，跨渲染器比较使用预乘 RGBA 平均通道误差。手工导入旧版自定义图库不会覆盖同名图片。
- 模块对照和固定样本不能覆盖任意第三方工程、所有连续操作组合或大工程性能。源代码备份与发布程序分开保存。
