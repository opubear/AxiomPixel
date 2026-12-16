# Pixel 工程约束

- `Axiom/` 是独立仓库，相邻 `../Axiom` 只读。引擎变更遵循[协作入口](../AGENTS.md)。保留鼠标事件快照和带事件参数的呈现变化回调，第三方依赖只初始化锁定版本。
- 游戏源码限于 `Pixel/Source/Runtime/{Gameplay,Simulation,Render,System}` 与 `Pixel/Source/Dev/Debug`。Gameplay 查询并影响 Simulation。Simulation 不依赖 Gameplay 或 Render，World 不持有纹理索引或 RHI 类型。
- 通用 System 服务不含领域类型。LLMView、提案与行为归 Gameplay。仅 `System/IO/Input` 适配 Gameplay，`PlayerInput` 留在 Gameplay/Actors。Application 装配 Input、Render 和 DebugUI，输入通过接口表达显示意图。依赖方向及 Garden、Performance 接点见[模块合同](../README.md#工程架构与模块)。
- 世界修改在完整提交边界生效。帧首发布，按区域版本复制。Skip 不推进游戏，Draw 只读自持有快照。
