# 画面、交互与内容资产

玩家可见内容于 2026-11-18 核对，引擎公开 RHI 合同于 2026-12-06 更新。本文按玩家可见内容组织现状与交付边界，美术资源、运行时接线和实际画面各自记录验收证据。

## 玩家体验与目标

画面应让玩家辨别地区、材料、生物和动作结果；普通游戏界面服务操作，调试视图服务开发验证。世界缩放、UI缩放和世界物理尺度独立，改变画面大小不能改变碰撞或资源规则。

已在 macOS 验证一次已提交的开采动作可触发一次声音。正式游戏仍以画面反馈，音频设备接入暂缓。[音效探查与边界](../../Docs/Architecture/RuntimeReviewEvidence-2026-12.md)

## 当前呈现分层

| 层 | 已实现 | 现行合同或配置 |
|---|---|---|
| 地区背景 | 森林四层视差、沙漠／雪山各一张全景；按相机处连续群落权重混合 | [世界生态群落](WorldBiomes.md)、[ArtAssets.json](../../Pixel/Content/ArtAssets.json) |
| 地形与元素 | 自然材质、矿物、水面、蒸汽与火；读取已提交材料 | [美术接入](../../Docs/ArtAssetIntegration.md)、[分层群落生成](../../Docs/BiomeWorldGeneration.md) |
| 地区装饰 | 草叶野花、干灌木、覆雪小石；根据提交地形显示，不参与碰撞和产物 | [世界生态群落](WorldBiomes.md) |
| 风与场 | 普通视图的短轨迹／柔和折光；F1为合成力方向调试视图 | [工程入口](../../README.md)、[世界表示](../../Docs/WorldRepresentation.md) |
| 昼夜与季节光照 | 2026-11-11加入晨昏、蓝色夜光、连续季节色调与日长；场景统一调色，UI/F1保留原色 | [昼夜与季节](WorldCalendar.md) |
| 局部照明 | 地上火把精细烘焙，手持火把、火和岩浆泛洪；方块变化更新阴影 | [火把与局部光照](LocalLighting.md) |
| 最终色调映射 | 场景乘色后默认执行ACES近似tonemapping，压缩高亮；UI与F1方向诊断旁路 | [Tonemapping合同](Tonemapping.md) |
| 角色与怪物 | 玩家分层行走／跳落动画，朝向跟随水平移动、停止后保留；木头人、居民简易呈现、八类怪物动作 | [美术接入](../../Docs/ArtAssetIntegration.md)、[怪物](../../Docs/Monsters.md) |
| 构式与设施 | 已有弹体、设备、育圃表现；通过正式动作和领域状态驱动 | [构式实现](../../Docs/Architecture/FormulaComposition.md)、[设备](Devices.md) |
| 原生游戏UI | 7个快捷格、42格背包展示，火把、木棍图标和真实持有高亮；在后处理后叠加 | [原生背包UI](NativeInventoryUI.md) |
| 内建游戏菜单 | 原生像素画布；编辑调试文本时Escape先取消编辑，否则优先收起背包、再打开菜单；再次Escape或 `Return to game` 返回，`Quit game` 退出；菜单拦截游戏输入，不改变全局暂停 | [正常关闭与菜单](../../Docs/Architecture/CloseRequests.md) |
| 构式配置 | 手持木棍时快捷栏提示 C。原生面板支持鼠标和键盘，打开时接管游戏输入 | [游戏内配置合同](../../Docs/Architecture/FormulaComposition.md#游戏内配置) |
| 时间显示 | 快捷栏顶部显示季节、季内日期及24小时制时间；F2查看年份与调节日历 | [昼夜与季节](WorldCalendar.md) |
| 开发UI | F2 顶部提供常用模拟和工具操作，下方按专题展开。F4 直接编辑构式源码，按需展开夹具和运行诊断。 | [工程入口](../../README.md) |

目前不是完整玩家HUD：没有已交付的装备面板、拖拽交易、通用物品使用、知识图鉴或正式新手引导。开发面板能操作某个功能，不等于该功能已经完成面向玩家的交互设计。

## 显示与输入边界

- Pixel 默认使用引擎的光栅配置。渲染策略可在初始化后查询所选 GPU、录制队列及格式用途，按设备实际启用的特性选择绘制路径。启动请求无法满足时，诊断按 GPU 列出缺少的能力。[引擎设备能力与协商](../../Axiom/.awtcontext/GlobalDoc/Architecture.md#渲染设备能力与协商)
- Pixel 的离屏 Pass 使用引擎默认的不透明黑色清屏。需要在同一附件上叠画时，渲染策略可按 Pass 指定保留已有像素或清为指定颜色。[引擎离屏颜色附件合同](../../Axiom/.awtcontext/GlobalDoc/Architecture.md#离屏颜色附件)
- Pixel 用带初始数据的顶点和索引缓冲绘制全屏网格。材质图集在首次采样前完成上传，缺少背景图时，世界 Pass 的背景描述符复用已上传的材质图集。[几何初始化](../../Pixel/Source/Runtime/Render/PixelRender.cpp) · [图集上传与绑定](../../Pixel/Source/Runtime/Render/Passes/UploadPass.cpp)
- Pixel 的世界、角色和后处理 Pass 沿用单顶点流和从偏移零写入的片元常量。需要切换混合、剔除、深度或按阶段使用常量时，渲染策略可通过公开 RHI 创建与目标兼容的管线，并将已录入命令的管线保留到 GPU 使用结束。[引擎光栅管线合同](../../Axiom/.awtcontext/GlobalDoc/Architecture.md#光栅管线状态与阶段常量)
- 引擎已开放多组资源绑定、实例顶点输入、深度和多颜色离屏目标、MSAA 解析以及同帧 Compute 写图后采样。Pixel 的游戏渲染策略仍持有自身的 Pass、shader 和帧槽资源。[引擎公开 RHI 合同](../../Axiom/.awtcontext/GlobalDoc/Architecture.md#反射描述符与帧槽资源)
- 交换链重建后，引擎按 Render 域名字 `RHI.PresentationChanged` 通知 Render 与 ImGui，Pixel 渲染策略随回调更新尺寸相关资源。[引擎事件订阅合同](../../Axiom/Source/Core/Events/README.md)
- `GameConfig.json` 的 `SceneScale` 与 `UIScale` 独立控制场景与UI显示；连续空间仍为每格50厘米，见[空间单位](../../Docs/WorldUnits.md)。
- 键鼠由 Input 适配到 Gameplay；点击使用输入事件自带的鼠标与窗口快照，左键按住持续触发并使用每帧更新的指针，松开、暂停或UI接管后停止。间隔与边界见[鼠标持续触发合同](../../Docs/Architecture/GameActions.md#鼠标按住与左键持续触发2026-11-14)。Gameplay核心不依赖Input、Render或ImGui。
- 渲染消费自持有的冻结帧；世界、权威角色、物品、构式和UI应解释同一提交；玩家显示位置另有预测推进。角色预测仅用于呈现，权威碰撞和保存仍属于模拟。
- 场景完成后先合成线性照明并执行tonemapping，再叠加原生UI与开发UI，最后由sRGB呈现目标编码。
- F1隐藏普通场景效果，用方向颜色诊断力场；它不表达强度，也不代替普通画面的体验验证。

三线程、帧槽、发布与关闭合同见[隔帧并行](../../Docs/Architecture/ParallelFrames.md)和[独立模拟线程](../../Docs/Architecture/SimulationThread.md)。

菜单、背包和育圃指南使用引擎 FreeType/HarfBuzz 塑形，将随游戏分发的中英文字体字形绘入原生画布。文字与命中区域共享 UI 缩放。[引擎字体合同](../../Axiom/Source/Render/Text/README.md)

原生菜单可切换中文和英文。启动时 `PIXEL_UI_LOCALE=zh_CN.UTF-8` 可选用中文，空值或无效配置回退到英文。地区译文按引擎的语言回退顺序查找。育圃指南显示存储错误时保留原始诊断，绘制时给不可显示的字节加上占位符。开发面板沿用自身文案。[本地化目录](../../Pixel/Content/Localization) · [原生界面合同](NativeInventoryUI.md)

## 资产管理与交付

| 位置 | 管理用途 | 分发含义 |
|---|---|---|
| `ArtRaw/` | 早期第三方原包、许可、候选与生成原件 | 本地素材目录被Git忽略；索引可读不代表全新checkout拥有原包 |
| `RawData/Materials/Biomes` | 新群落材质原件、制品、提示词、校验和恢复脚本 | 保留全部可复制的64像素制品 |
| `RawData/Environment/Biomes` | 沙漠／雪山原件与2560×1440制品 | 可校验并恢复当前背景 |
| `RawData/Monsters` | 怪物原包、许可、动作清单与预览 | 运行接入使用整理后的制品与清单 |
| `Pixel/Content` | 运行时PNG、游戏资产JSON与来源映射 | 游戏只读此处；PNG和许可复制件按当前规则被Git忽略，发布包须单独携带 |

素材包若解压到仓库根目录 `Content/`，应按[资源目录排障](../../Docs/ArtAssetIntegration.md#文件存在但启动报找不到png)校验并复制到 `Pixel/Content/`。启动错误中的绝对路径才是实际读取位置；文件在其他目录存在不能满足加载要求，编译也不会自动复制这些本地素材。

每次新增或替换资源应保留来源与许可／生成记录，更新 `SOURCE.json`、配置与哈希，并检查真实尺寸、动作网格、透明边缘及实际游戏效果。生成素材应注明工具与提示词，不将生成来源描述为第三方许可。候选库中的攻击特效或装备素材没有经过接线时只属于候选。

已有恢复入口：

```sh
python3 RawData/Materials/Biomes/install_runtime.py
python3 RawData/Environment/Biomes/install_runtime.py
```

怪物来源与恢复见[怪物素材说明](../../RawData/Monsters/README.md)。旧森林背景、自然材质和玩家仍依赖本地ArtRaw原件及其记录，目前没有覆盖所有运行资产的统一恢复命令。缺失资源应报告并恢复，不能静默用候选图或空白替代。

游戏启动时遇到坏美术清单或 PNG，会指出清单和具体错误；恢复相关 Content 文件后重新启动。检查失败的清单可以在同一资源存储对象内重新读取。

共享资产缓存避免反复解码和上传；成功载入的资源目前不支持热更新或逐出。新大图要核对CPU解码、上传缓冲和GPU三份成本；World的512MiB预算不包含这些美术资源。

## 后续内容与体验决策

| 待交付范围 | 前置决策 | 验收要点 |
|---|---|---|
| 玩家正式交互 | 将哪些F2/F4功能转成玩家可理解的操作；新手路径与反馈 | 不依赖调试术语即可完成观察、施放、建造与查看失败原因 |
| 装备与攻击动画 | 装备规则、图层插槽、工具／武器状态及事件时机 | 视觉与真实命中、资源消耗和角色状态一致 |
| 地区声音 | 音频资源、地区键映射、滞回与淡入淡出 | 按玩家所在地区切换，不能按GPU背景层数决定 |
| 背景扩展 | 沙漠／雪山是否需要独立多层视差、地下景观与重复策略 | 交界连续、远坐标稳定、构图重复可接受 |
| 资产可复现分发 | 旧ArtRaw依赖、许可携带与统一安装入口 | 干净环境能准备完整Content并启动，而非只有JSON通过检查 |

当前没有BGM资源或播放逻辑；以上条目是待决策范围，不是已承诺的版本内容。

验证按改动选择 ArtAssets、TerrainAssets、CharacterAnimation、Monsters、Biomes、InventoryUI、PixelScale 和相关输入专项；视觉改动追加对应原生GPU smoke与实际画面检查。历史结果见各合同带日期章节。2026-11-10 文档整理未重新生成素材或运行GPU；2026-11-11 引擎字体实现已另行完成字体像素及 Pixel 原生UI GPU 回归，范围见字体合同。
