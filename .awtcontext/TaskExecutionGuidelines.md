# Pixel 执行与验证

- 查询和共享文档整理无需建任务。持续工作核对任务反馈和上下文裁剪。涉及引擎时分别检查两仓状态、实际源码和构建配置。
- CPU 改动构建受影响目标并运行对应 CTest。游戏渲染改动构建 Pixel 并验证相关 GPU 场景。涉及共用引擎接口、shader 构建接入或构建迁移时，追加 AET 构建和适用的集成检查。[命令与环境](../README.md#验证和性能)
- 功能变更按[文档规则](GlobalDoc/DocumentationGovernance.md)同步。持续任务记录需求、验收和实际证据，区分编译、CPU/mock、GPU、视觉及未覆盖项。用 `task complete` 提交摘要并确认，收尾运行 `awt check`。
