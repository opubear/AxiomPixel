# AxiomPixel 架构、模块与现状分析报告

- **文档状态**：静态分析报告（设计参考，非功能交付或验收结论）
- **核对日期**：2026-12-02（基于 `main` 分支当前工作区代码与文档）
- **分析范围**：`Pixel/Source` 全量源码与 Shader、`UnitTest` 测试与门禁配置、引擎接口衔接及现行项目文档
- **验证边界**：本报告基于源码与文档静态审查，未执行新的编译、CPU/GPU 回归或实机性能基准

---

## 1. 项目概览与模块划分

AxiomPixel 是基于独立 `Axiom` 引擎（`PixelMain` 分支）开发的 2D 像素沙盒原型，核心产品愿景为**物理/元胞模拟 + 可编程构式（Formula DSL）+ 受控世界意志（LLM）**。

当前 `Pixel/Source` 共 **301 个源码/Shader 文件、约 29,843 行代码**；`UnitTest` 共 **109 个测试文件、约 26,517 行代码**（测试与生产代码比约 **0.89:1**），工程化与回归验证纪律非常突出。

### 1.1 顶层模块与代码分布

| 顶层模块 | 文件数 | 代码行数 | 占比 | 核心职责 |
| --- | ---: | ---: | ---: | --- |
| `Runtime/Gameplay` | 146 | 13,686 | 45.9% | 会话协调、动作/权限、角色/怪物、库存/设备、构式宿主、观测/LLMView/WorldWill、原生 UI、持久化、组合根 |
| `Runtime/Simulation` | 49 | 7,247 | 24.3% | 分块世界、双缓冲、流式加载、自然生成、元胞材料、持续力场源、7 套风场策略、昼夜日历 |
| `Runtime/Render` | 57 | 4,112 | 13.8% | 呈现快照、美术资源缓存、局部光照烘焙/泛洪、RHI Pass 编排与 Slang Shader |
| `Runtime/System` | 28 | 2,993 | 10.0% | 独立 `formula/2` DSL 编译器与运行时、文件原子 I/O、分块页内存容器、通用 LLM 接口、`IO/Input` 适配 |
| `Dev/Debug` | 21 | 1,805 | 6.0% | ForceGarden 演示场景、ImGui 调试/构式编辑器、性能采样插桩、FakeModel 与离线 Demo |

### 1.2 核心依赖拓扑（含现状偏差标注）

```mermaid
flowchart TD
    App["Gameplay/Application (PixelGame 组合根)"]
    Render["Runtime/Render (PixelRender / GamePresentation)"]
    Input["Runtime/System/IO/Input (PixelInput)"]
    Gameplay["Runtime/Gameplay (PixelGameplay / GameSession)"]
    Sim["Runtime/Simulation (PixelWorld)"]
    Sys["Runtime/System (Formula / IO / Memory / LLM / Serialization)"]
    DebugUI["Dev/Debug/UI (PixelDebugUI)"]
    Garden["Dev/Debug/Garden (PixelGarden)"]
    Perf["Dev/Debug/Performance (PixelPerformance)"]

    App --> Render
    App --> Input
    App --> Gameplay
    App --> DebugUI

    Render --> Gameplay
    Input --> Gameplay
    Gameplay --> Sim
    Gameplay --> Sys
    Sim --> Sys

    Sim -.->|"允许的插桩"| Perf
    Gameplay -.->|"现状: PUBLIC 硬链接 (边界泄漏)"| Garden
    Render -.->|"现状: friend 访问 GameWorld"| Gameplay
```

---

## 2. 架构与设计的亮点（清晰之处）

整体来看，项目的**顶层分层意识、确定性设计与测试覆盖深度明显高于常规原型项目**：

1. **明确的单向依赖与自动化边界门禁**
   - 顶层遵循 `System → Simulation → Gameplay → Render` 的单向分层，并由 [PixelGame](../../Pixel/Source/Runtime/Gameplay/Application/PixelGame.h) 作为唯一组合根装配输入、呈现、调试 UI 与模型提供者。
   - [VerifyModuleBoundaries.cmake](../../UnitTest/cmake/VerifyModuleBoundaries.cmake) 在测试期扫描全部源码 `#include`，自动阻断 `Simulation` 反向依赖 `Gameplay/Render`、通用 `System` 服务反向依赖业务层、`Input` 绕过端口直连 `Simulation/Render` 等违规引用。
2. **严谨的双缓冲与完整提交模型**
   - 模拟层通过 [WorldBuffers](../../Pixel/Source/Runtime/Simulation/World/WorldBuffers.h) 配合 Chunk 级写时复制（[WorldChunk](../../Pixel/Source/Runtime/Simulation/World/WorldMap.h) 共享 `ChunkPayload`），使渲染与观测读者始终只消费已封印的 `shared_ptr<const WorldBuffer>`，避免读到半步状态。
   - 渲染、游戏、模拟三线程所有权边界清晰；世界修改经统一动作入口排队、执行并产出 `ActionReceipt` 与因果事实（`DomainFactBuffer`），可追溯性和确定性极强。
3. **高内聚、可独立复用的基础子系统**
   - `Runtime/System/Formula` 是纯 C++20 标准库实现的独立子项目，语言编译器/虚拟机与游戏宿主适配层（[FormulaBridge](../../Pixel/Source/Runtime/Gameplay/FormulaBridge/FormulaBridge.h)）彻底解耦。
   - 呈现数据构造与原生 UI（[InventoryUI](../../Pixel/Source/Runtime/Gameplay/UI/InventoryUI.h)）拆分为“纯 CPU 投影/布局/绘制 + 极薄 GPU 上传”，使绝大多数核心规则都能在无窗口、无 GPU 的 CPU 回归测试中稳定验证。

---

## 3. 代码与架构层面的主要问题

随着多阶段迭代与能力叠加，**局部核心类膨胀、渲染管线历史包袱与部分边界妥协**已成为当前主要架构隐患。

### 问题 1：`GameSession` 演变为“多文件拆分型 God Object”

- **现状与代码证据**
  - 虽然单文件行数控制得较为克制，但实际有 **13 个 `.cpp` 文件**横跨 `GameSession/`、`Actions/`、`Construction/`、`Items/` 四个目录，共同实现同一个 `class GameSession` 的成员函数。
  - [GameSession.h](../../Pixel/Source/Runtime/Gameplay/GameSession/GameSession.h) 达 251 行，直接 `#include` 了 18+ 个领域头文件，暴露 60+ 个公开方法并持有 40+ 个成员字段（世界、角色、生态、设备、库存、掉落、构式、权限、知识、WorldWill 记忆、观测、事实、育圃、存档、日历、模拟线程等）。
- **影响与症结**
  - 拆分 `.cpp` 只是物理上分散了代码，并未解耦状态所有权与依赖扇出；任何修改都会引发大范围重编译，后续新增玩法系统（如制造、任务、NPC 生活）也容易继续向 `GameSession` 堆叠字段。

### 问题 2：渲染管线离屏目标/描述符组合爆炸，且存在“逐怪物全屏 Ping-Pong”

- **现状与代码证据**
  - 在 [PixelRender.cpp](../../Pixel/Source/Runtime/Render/PixelRender.cpp)（`CreateColorTargets`）与 [RenderResources.h](../../Pixel/Source/Runtime/Render/Passes/RenderResources.h)（`FrameResources`）中，**每个帧槽分配了 5 张全屏 RGBA8 离屏纹理**（`Color`、`WindColor`、`FormulaColor`、`MonsterColor`、`CharacterColor`）以及 **13 个组合式 DescriptorSet**，用以穷举 `HasWind`/`HasFormula`/`HasCharacter` 的开关组合。
  - 在 [SceneObjectsPass.cpp](../../Pixel/Source/Runtime/Render/Passes/SceneObjectsPass.cpp)（L72–L106）中，为了合成含半透明像素的怪物帧，代码对**屏幕上的每一只怪物都切换一次离屏目标、开启一次完整 RenderPass 并执行全屏像素读取/混合拷贝**（在 `FormulaColor` 与 `MonsterColor` 间来回 Ping-Pong）。
  - 引擎底层 `Axiom/Source/HAL/RenderHardwareInterface/RHIRasterResources.h` 中的 `RHIRasterPipelineDesc` **已支持 `AlphaBlend` 与自定义 `VertexStride` / `VertexAttributes`**，但 Pixel 渲染器仍停留在“全屏 Quad + Fragment 手工 `lerp` 合成”的早期写法。
- **影响与症结**
  - 显存占用与带宽开销随屏幕分辨率和帧槽数倍增；同屏动态实体（怪物、粒子、构式特效、居民）增多时，RenderPass 切换和全屏拷贝开销线性恶化，难以支撑丰富场景表现。

### 问题 3：`Runtime → Dev` 边界泄漏与 `friend` 穿透

- **现状与代码证据**
  - [Gameplay/CMakeLists.txt](../../Pixel/Source/Runtime/Gameplay/CMakeLists.txt) 使生产核心目标 `PixelGameplay` 直接 `PUBLIC` 链接了 `PixelGarden`（`Dev/Debug/Garden`）。
  - `ForceGardenState` 及 `debug::InitializeForceGarden` / `debug::StepForceGarden` 被硬编码进 [GameSession.h](../../Pixel/Source/Runtime/Gameplay/GameSession/GameSession.h)、[GameSession.cpp](../../Pixel/Source/Runtime/Gameplay/GameSession/GameSession.cpp)、[SessionPersistence.cpp](../../Pixel/Source/Runtime/Gameplay/GameSession/SessionPersistence.cpp)（存档数据）以及 [GamePresentation.cpp](../../Pixel/Source/Runtime/Render/GamePresentation.cpp)（渲染帧）。
  - [VerifyModuleBoundaries.cmake](../../UnitTest/cmake/VerifyModuleBoundaries.cmake) 仅检查了 `Simulation/System → Dev`，尚未拦截 `Runtime/Gameplay` 和 `Runtime/Render` 反向依赖 `Dev/`。
  - [GameSession.h](../../Pixel/Source/Runtime/Gameplay/GameSession/GameSession.h) 将 `GamePresentation` 声明为 `friend`，使 [GamePresentation.cpp](../../Pixel/Source/Runtime/Render/GamePresentation.cpp) 直接访问非 `const` 的 `session.GameWorld` 修改发布预算配额，绕开了“Session 对外只暴露 `const World &`”的设计约束。
- **影响与症结**
  - 测试/演示场景污染了生产存档格式、观测 DTO 与渲染帧结构；渲染层对会话私有状态的直接修改增加了生命周期与并发维护的心智负担。

### 问题 4：`World` 门面过载，历史兼容与实验性代码占比偏高

- **现状与代码证据**
  - [World.h](../../Pixel/Source/Runtime/Simulation/World/World.h) 公开超过 50 个方法，混合了核心世界操作、历史兼容接口（`SetForceDirection`、`ConfigureWind`、`PlaceDirt`/`RemoveDirt`）、具体风场实现指针（`GetAdaptiveWind`、`GetLbmWind`、`GetPixelWind`、`GetWind`）以及外部消费者发布内存记账（`PublicationOwners`、`ReservePublicationBytes`）。
  - `Runtime/Simulation/World/Environment/Wind/` 维护了 **7 套风场策略（17 个文件、2,647 行，约占全项目 9%）**，其中 Reference、Adaptive、CPU LBM 均明确不承诺实时性能，且游戏默认运行 `Empty`。
- **影响与症结**
  - 实验性求解器与生产世界耦合在同一个静态库 `PixelWorld` 中，增加了编译、回归和接口演进负担。

### 问题 5：`Actor / Component` 抽象偏浅，扩展性受限

- **现状与代码证据**
  - [Actor.cpp](../../Pixel/Source/Runtime/Gameplay/Actors/Actor.cpp) 的构造函数、`TakeDamage` 与 `CaptureState` 大量按 `ActorKind` 及具体 `MonsterComponent`/`HealthComponent` 编写硬编码分支，组件未形成真正的行为多态或系统级批处理。
  - [Actor.h](../../Pixel/Source/Runtime/Gameplay/Actors/Actor.h) 的 `GetComponent<T>()` 每次调用均线性遍历 `std::vector<std::unique_ptr<Component>>` 并做 `dynamic_cast`；[Actors.h](../../Pixel/Source/Runtime/Gameplay/Actors/Actors.h) 上限写死 `MaximumCount = 256` 且槽位分配为线性扫描。
- **影响与症结**
  - 当前实体数量少时尚无明显性能问题，但在引入居民生活、更多怪物群落、召唤物/交互实体后会带来维护复杂度与热路径开销。

### 问题 6：独立模拟线程并行收益与同步开销错配

- **现状与代码证据**
  - 在 [PixelGame.cpp](../../Pixel/Source/Runtime/Gameplay/Application/PixelGame.cpp)（`Tick`）与 [SimulationWorker.h](../../Pixel/Source/Runtime/Gameplay/GameSession/SimulationWorker.h) 中，模拟线程每帧与游戏线程并行执行并在帧末强制 join；但并发执行的“游戏侧任务”目前仅包含轻量级的 `PlayerFrame.Advance` 与 `Input.UpdateCamera`。
  - 与此同时，`BeginFrame`、`ClearPlayerInput`、`RefreshReadView`、`SynchronizeReadViews` 等主机调用均通过 `Worker->Invoke(...)` 同步切到模拟线程等待返回。
- **影响与症结**
  - 确定性与线程安全保证非常扎实，但当前三线程架构的吞吐收益有限，未来需将较重的 CPU 呈现计算（如可见区快照打包、光照更新）更充分地与模拟步重叠，才能发挥多核价值。

### 问题 7：工程实现层面的局部技术债

- **手写位置敏感文本序列化**：[GameplaySaveData.cpp](../../Pixel/Source/Runtime/Gameplay/Persistence/GameplaySaveData.cpp) 等 Codec 使用 `std::istream` 按位置顺序解析并嵌套 `if (version >= 4)` 分支，字段顺序脆弱，新系统接入存档的迁移成本高。
- **分散的环境变量读取**：`std::getenv("PIXEL_...")` 散落在 [PixelGame.cpp](../../Pixel/Source/Runtime/Gameplay/Application/PixelGame.cpp) 与 [GameSession.cpp](../../Pixel/Source/Runtime/Gameplay/GameSession/GameSession.cpp) 内部，缺乏统一的启动配置对象注入。
- **残留契约与枚举**：如 [WorldWill.h](../../Pixel/Source/Runtime/Gameplay/WorldWill/WorldWill.h) / [WorldWill.cpp](../../Pixel/Source/Runtime/Gameplay/WorldWill/WorldWill.cpp) 仍保留已退出现行主流程的 `Ready` 状态和旧提示文案（[ProductStatus.md](../../.awtcontext/GlobalDoc/ProductStatus.md) 亦有记录）。

---

## 4. 产品化与游戏体验层面的不足

从项目整体投入产出与玩法完成度视角看，当前最核心的短板是**“底层基础设施超前建设，而玩家核心闭环明显滞后”**：

1. **工程投入重心失衡**
   - 项目已构建了完整的权限分级、游标分页、租约过期、因果事实追踪的 LLM 观测与干预体系（`LLMView` + `WorldWill` + `Authority` + `Knowledge` + `Observation` 合计超 3,400 行）以及多版本原子检查点持久化（`Persistence/` 1,388 行，支持 `world.meta v7` / `Gameplay v6`）。
   - 但当前默认游玩状态下：**存档默认关闭**、**世界意志仅接离线随机 `PseudoLLM`**、**风场默认 `Empty`**；面向普通玩家的“探索 → 采集/掉落 → 学习与编辑构式 → 建设设备与家园 → 成长与长期回报”闭环尚未跑通。
2. **交互过度依赖开发面板，原生 UI 与引擎能力脱节**
   - 构式编辑（F4）、设备/育圃/祈祷/昼夜控制（F2）仍以 ImGui 调试界面为主入口。
   - 原生背包与 ESC 菜单（[CanvasPainter.cpp](../../Pixel/Source/Runtime/Gameplay/UI/CanvasPainter.cpp)）仍采用**硬编码 5×7 ASCII 点阵字**在 CPU 像素缓冲上手绘，**不支持中文**；而 `Axiom` 引擎其实已经提供了 FreeType/HarfBuzz 文字塑形和 `LocalizedString` 本地化能力，Pixel 尚未接入。
3. **关键游戏模块缺口**
   - **音频系统缺失**：全仓目前没有任何音效（SFX）、环境音或背景音乐（BGM），动作打击、构式施放与环境变化缺乏听觉反馈。
   - **玩法内容未闭合**：居民仅有几何占位、缺少专用美术与生活行为；怪物缺乏掉落奖励与成长反馈；50 格实体背包与通用装备仍停留在提案阶段；昼夜四季目前主要影响光照色调，尚未联动天气、温度、积雪或生物作息。
   - **运行态错误降级策略偏硬**：生产路径中较多使用 `throw std::logic_error` / `std::invalid_argument` 甚至 `std::terminate()`，适合测试阶段暴露不变量违背，但面向正式运行态仍需补充资源损坏、配置异常等场景的温和降级与错误提示。

---

## 5. 分优先级改进建议

| 优先级 | 改进方向 | 具体落地建议 | 预期收益 / 验收信号 |
| --- | --- | --- | --- |
| **P0** | **渲染管线去 Ping-Pong 与硬件合批** | 启用引擎已有的 `RHIRasterPipelineDesc::AlphaBlend` 与自定义顶点属性，将 `SceneObjectsPass` / `CharacterPass` 重构为单场景 Color Target 上的 Sprite 批量/逐图元绘制，消除 5 张全屏离屏 Target、13 个组合 DescriptorSet 及逐怪物全屏 Pass | 离屏显存与 Pass 数量大幅下降；同屏 20+ 怪物帧耗不再线性暴涨 |
| **P0** | **跑通不依赖 F2/F4 的最小可玩闭环** | 按 [ProductStatus.md](../../.awtcontext/GlobalDoc/ProductStatus.md) 选定一条短试玩闭环（探索/开采 → 构式使用/调整 → 资源与设备建设 → 可感知的家园反馈），在此前暂缓扩展未启用的底层协议与求解器 | 普通玩家仅通过原生交互即可理解目标、完成一轮体验并获得明确反馈 |
| **P1** | **拆解 `GameSession` 与消除 `friend` 穿透** | 将分散在 13 个 `.cpp` 中的职责拆为独立协作者（`ActionDispatcher`、`PersistenceCoordinator`、`PublicationCoordinator`、`WorldWillBridge`），`GameSession` 退化为薄协调门面；用显式发布预算端口替代 `friend class GamePresentation` | `GameSession.h` 体积与依赖扇出显著缩减；新增子系统无需修改核心头文件 |
| **P1** | **收紧 `Runtime → Dev` 边界** | 将 `ForceGarden` 从 `PixelGameplay` 静态链接与核心存档结构中剥离，改为可注入场景钩子（或正式转正为 Gameplay 内容模块）；在 [VerifyModuleBoundaries.cmake](../../UnitTest/cmake/VerifyModuleBoundaries.cmake) 中补齐 `Gameplay/Render` 禁止反向依赖 `Dev/` 的规则 | `PixelGameplay` 不再依赖 `Dev/Debug/Garden`，生产代码与开发夹具彻底分层 |
| **P1** | **接入引擎字体/本地化 & 收拢启动配置** | 将原生 UI 逐步迁移至引擎的 FreeType/HarfBuzz 与 `LocalizedString`，替代 5×7 ASCII 手绘字；将分散的 `std::getenv` 收拢到应用启动期统一构造 `RuntimeConfig` 注入 | 原生 UI 支持中英文与高清晰文本渲染；配置可集中校验与复现 |
| **P2** | **瘦身实验代码与升级序列化格式** | 确定主用风场策略后，将仅作研究对照的 Reference/Adaptive/LBM 求解器移入 Benchmark/实验目标；为 `GameplaySaveData` 引入结构化块/键值格式，清理 `WorldWill` 废弃的 `Ready` 状态 | `PixelWorld` 编译与维护面缩小；后续扩展物品/装备/NPC 字段更安全 |
| **P2** | **补齐音频反馈层与演进 Actor 模型** | 规划最小音频子系统（采集、施放、命中、环境氛围音）；在实体类型扩张前，将 `Actor` 的 `dynamic_cast` 查找替换为类型槽位索引，弱化硬编码 `ActorKind` 分支 | 视听打击感与世界沉浸感成形；支持更大规模生态与 NPC 实体 |

---

## 6. 结论

AxiomPixel 在**分层纪律、并发确定性、独立 DSL 抽象和自动化测试覆盖**上打下了非常扎实的工程基础；当前最需要警惕的是**“架构先于玩法膨胀”**以及**“渲染管线与 `GameSession` 的局部累积债”**。建议近期优先以**“渲染合批减负 + 最小玩家闭环落地”**为主线，中期同步推进 **`GameSession` 拆分、`Runtime/Dev` 彻底解耦与原生 UI/文本能力接入**，将已有深厚的底层能力转化为玩家可直接感知的产品体验。
