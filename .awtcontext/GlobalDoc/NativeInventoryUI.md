# 原生背包 UI

现状核对：2026-11-18。现行玩法摘要见[构式、资源与背包系统](SystemsFormulaItems.md)。

左上角常驻七个快捷格，Tab在其下方展开六行七列库存，布局从左上角按视口缩放。木棍独立实例、掉落拾取和统一手持使用见[手持物品合同](HandheldItems.md)。

## 交互与领域边界

2026-11-11起，快捷栏顶行显示同一已提交帧的季节、季内日期与时刻；无日历发布时保留 `QUICK SLOTS`。日历规则和调试入口见[昼夜与季节](WorldCalendar.md)，UI按显示分钟缓存，不每模拟步重画。

- 1–7或左键点击快捷格选择；展开后左键点击物品绑定到选中快捷格。同一资源可绑定多个快捷格，均引用同一实际数量。
- Tab每次press开合一次，repeat/release不重复切换。Escape优先关闭背包；背包关闭时开合[游戏菜单](../../Docs/Architecture/CloseRequests.md)，选择 `Quit game` 才退出。
- 快捷格选择会返回普通工具；原有元素笔刷移到Shift+1–4，F2入口保留。开包不暂停游戏，面板外仍接受世界输入。
- 面板内左右键（含空格、边框与说明区）均被消费，隐藏的背包区不截获点击。输入使用事件自带的窗口/帧缓冲尺寸换算，不套用之后的窗口尺寸。
- 读取GamePresentation已发布帧中玩家ContainerId对应库存；不通过UI查询或写入可变Inventory。缺少发布时显示空值，世界epoch/身份或容器替换时重置绑定和展开状态。
- Inventory 汇总 14 类资源与火把的数量，可保存最多 21 个独立木棍实例，总量容量 4096。背包在配置指定的位置展示初始物品，其余资源依物品定义顺序占用固定展示格，额外的木棍使用剩余格。七个快捷格引用实际库存，初次发布背包时应用角色配置中的快捷绑定，随后可手动重绑。火把用完后保留快捷引用，再取得时恢复显示。 [角色初始背包](Items.md#角色初始背包)
- 木棍按实例施放，方块共享放置实现。可用的手持格及其背包格显示金色高亮。新建或读档时已在背包里的木棍按起始布局展示。之后从地上拾起的木棍会自动绑定并选中可用快捷格，即使拾取发生在界面第一次显示之前。快捷选择和绑定只在本次会话有效。

## 模块与绘制

`Gameplay/UI/InventoryUI` 管理状态、稳定槽位映射与布局命中。`InventoryPainter`复用`CanvasPainter`矩形与引擎塑形后的字形，结合资源图标产生自持有RGBA像素画布。画布固定396×520逻辑像素，关闭时背包区域透明。视口缩放与命中使用同一布局合同。

Application持有UI并将其注入System/IO/Input。Input先处理UI命中，再调用原有游戏动作。UI不依赖Input或Render；Simulation和Items无需知道界面存在。

`Render/UI/CanvasOverlay` 只负责上传与GPU绘制。Render.FrameBegin在世界快照发布后取得UI画布，Draw不读取可变游戏状态。每个in-flight帧槽持有独立纹理/上传资源与revision；未变的画布不重绘、不上传。缓存版本仅在完整帧录制成功后提交，失败仍重试上传。

顺序是世界、风、场景物体、角色、场景后处理、原生背包、原生ESC菜单、开发调试overlay（菜单打开时隐藏）。UI在present pass中使用自己的shader和sRGB纹理，透明像素discard，背包每帧一次UI draw，ESC菜单可见时另一次；游戏调色不影响UI。重建交换链时重建present pipeline/descriptor，恢复全屏viewport后再调用debug overlay。未使用ImGui或引擎UI draw list，无需修改Axiom子模块。

## 验证入口

```sh
cmake --build build-cpu --target PixelInventoryUITests PixelInputTests PixelTests -j4
ctest --test-dir build-cpu -R '^Pixel\.(InventoryUI|Input|Actions|ModuleBoundaries)$' --output-on-failure
build-cpu/bin/Debug/PixelTests --rendering-only
cmake --build build --target Pixel Axiom PixelRuntimeSmoke -j4
(cd Pixel && PIXEL_UI_CAPTURE_DIR=/private/tmp/pixel-ui ../build/tests/PixelRuntimeSmoke --inventory-ui-only)
```

CPU检查真实数量投影、绑定/耗尽/重新取得、世界替换、空发布、42格和7快捷格、缩放命中、Tab重复事件、Escape、点击不穿透，以及后处理之后的绘制顺序、三帧槽缓存、录制失败重试和resize。GPU专项使用生产组合根，并将实际UI shader叠加到可读场景后处理目标，逐像素校验颜色、透明区和调色隔离。具体运行结果见AWT任务记录。

## 双语文字与随包资源

原生背包、日历、育圃引导、ESC 菜单和[构式配置](../../Docs/Architecture/FormulaComposition.md#游戏内配置)通过游戏的 NativeText 共享语言和字号缓存。启动时读取 `PIXEL_UI_LOCALE`，支持英文和中文的语言、文字及地区标签，也接受 POSIX 格式。比如 `zh-CN`、`zh_CN.UTF-8` 和 `zh_Hant_TW.UTF-8@pinyin` 都选择中文，查表时保留文字与地区、忽略编码与修饰符。未设置、空串或格式无效时选择英文。格式合法的标签会保留，按该地区、父语言、英文的顺序查表。菜单右上角的“中文”／“EN”按钮在当前会话切换语言，各画布在下次显示时按新语言绘制。命中使用同一逻辑画布与缩放参数。资源位于 Pixel 项目的 `Content/Localization/{en,zh}.json` 和 `Content/Fonts/PixelUI.otf`。UI 使用引擎 FreeType/HarfBuzz 塑形，在 CPU 画布中按字形 coverage 混合，位于色调映射之后的原生通道按帧槽上传。整倍与小数 UIScale 共用布局。文字超出画布时在边缘裁剪，按钮按实际字形 advance 居中。

转换表沿所选地区的父语言、英文、调用方提供的原文、键逐级回退。中文子集涵盖转换表实际使用的字符、可打印 ASCII、语言按钮及替代字符。未包含的字符显示字体的缺字框。字体、表或格式损坏会使资源加载失败。美术包和翻译表随发布内容一起分发。

育圃创建失败时，指南先显示本地化摘要，再按行显示文件系统诊断。绘制层保留有效 UTF-8 和制表符，将 CR、LF、CRLF 作为换行符。每个不能组成合法 UTF-8 字符的字节及其余 C0／DEL 控制字符显示为 `?`。回执保留原始字节，便于追查具体路径。

### 字体来源与补字

`PixelUI.otf` 由 Noto Sans CJK SC Regular 2.004 制作，© 2014–2021 Adobe，SIL OFL 1.1。发布包须同时保留 `Content/Fonts/OFL.txt`，文件内带版权声明和完整许可证。[上游固定版本](https://github.com/notofonts/noto-cjk/tree/Sans2.004) · [原始 OTF](https://raw.githubusercontent.com/notofonts/noto-cjk/Sans2.004/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf)

添加中文标签时更新转换表，使用上游字体和 HarfBuzz 的 hb-subset 在工程根执行下列命令。将原始字体存为 `/tmp/NotoSansCJKsc-Regular.otf`。

```python
import json
import pathlib
import subprocess

tables = pathlib.Path("Pixel/Content/Localization").glob("*.json")
characters = set(range(32, 127)) | set(map(ord, "中文�"))
for table in tables:
    strings = json.loads(table.read_text(encoding="utf-8"))["strings"]
    for label in strings.values():
        characters.update(map(ord, label))
subprocess.run([
    "hb-subset", "/tmp/NotoSansCJKsc-Regular.otf", "--notdef-outline",
    "--unicodes=" + ",".join(f"{c:X}" for c in sorted(characters)),
    "--output-file=Pixel/Content/Fonts/PixelUI.otf",
], check=True)
```

2026-12-06 在 Apple M5 / MoltenVK 上分别以 en、zh 启动 `PixelRuntimeSmoke --inventory-ui-only`，覆盖 0.5、1、1.5、4 倍 UI、菜单内切换语言、实际上传后的逐像素合成和着色顺序。CPU 覆盖语言切换后缓存失效、源文回退、中文表全部可见字形与缺字框。以下从 GPU 读回裁出对应区域：[英文背包](../../Docs/Architecture/ArchitectureReviewEvidence/inventory-en.png) · [中文背包](../../Docs/Architecture/ArchitectureReviewEvidence/inventory-zh.png) · [英文菜单](../../Docs/Architecture/ArchitectureReviewEvidence/menu-en.png) · [中文菜单](../../Docs/Architecture/ArchitectureReviewEvidence/menu-zh.png)
