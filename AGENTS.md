# AxiomPixel 协作入口

- 本仓库维护 Pixel 游戏。内嵌 `Axiom/` 是父仓库忽略的独立 Git 仓库，用 `./sync-axiom.sh` 同步 `PixelMain` 和锁定依赖。改引擎前阅读 [引擎约定](Axiom/AGENTS.md) 和引擎项目上下文，只在内嵌仓库的 `PixelMain` 修改并保留 AET。
- 相邻 `../Axiom` 仅供只读参考，禁止在那里修改、构建或执行 Git、AWT 写操作。工具仓库 `../AIWorkTask` 只读。
- 从本仓库根运行 `../AIWorkTask/awt context project` 读取约定和[共享索引](.awtcontext/GlobalDoc/DocIndex.md)。持续开发用 `task list` 定位任务、`context build <TaskID> --compact` 接续。任务状态通过 AWT CLI 维护。
- 游戏专用渲染、shader 和测试留在 Pixel。按 [工程 README](README.md#工程架构与模块) 的职责与依赖合同开发，新增依赖须通过 `Pixel.ModuleBoundaries`。
- 功能变更从[游戏系统入口](Docs/GameDesign/README.md)按[维护规则](.awtcontext/GlobalDoc/DocumentationGovernance.md)同步系统说明、唯一实现合同和 AWT 索引。
