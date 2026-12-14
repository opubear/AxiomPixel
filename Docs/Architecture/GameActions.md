# 游戏动作与会话控制入口

实现入口是 `GameAPI/Actions.h`、`Gameplay/Actions/GameActions.cpp` 和 `GameSession`。公共动作值只依赖标准库，不依赖 World、Formula、ImGui 或 RHI。运行时启用[独立模拟线程](SimulationThread.md)后，动作先返回 `Queued`，下一固定步执行并完成模拟后才交付终态、`ActionReceipt.ResolvedAt`和因果事实范围；`FindAction(RequestKey)`查询结果。未启用worker的领域夹具保留同步执行。M2已接入有界事实环及独立的[LLMView冻结查询](../../.awtcontext/GlobalDoc/LLMView.md)；WorldWill等待排队动作完成，不会把接纳当作成功。

## 调用与身份

宿主固定装配 Input、Debug、Driver 三个原生调用者，另为WorldWill分配受限调用身份。`CallerSession` 返回原生调用者当前的会话 token，`Submit(token, request)` 接收带 epoch、递增 sequence 和类型化 payload 的请求。Input可请求开采、放置、激活、设备操作、近距观测和重置；Debug/CPU Driver额外拥有风设置、程序应用和其他会话控制能力。`NativeCaller` 与 `Execute` 是可信本地装配的便利入口，不是外部协议字段。WorldWill只可提交干预动作，模型适配器不持有调用凭据，不能把自报来源转换为Debug身份。

`Execute` 为原生调用分配下一个序号，再进入同一个 Submit。每个调用者保存高水位及最近64条终态回执。拒绝也消耗合法的新序号；重复返回原回执，已淘汰返回 DuplicateExpired，永不重放。调用者和 epoch 在去重前核验。重置、加载与恢复更新 epoch 和全部调用者 token；进程内不同 GameSession 不复用这些身份。计数器耗尽致命失败，不回绕。此机制不跨进程持久化。

示例（可信 CPU driver）：

```cpp
const auto result = session.Execute(pixel::NativeCaller::Driver,
    pixel::api::MineRegion{{520, 512}, uint32_t(pixel::CellTypeId::Dirt)});
```

外部请求必须保留第一次的 token、epoch、sequence 和 payload 才能重试；修改参数使用新序号。`LastAction` 是 UI 读取最近原生回执的短期借用，下一次调用或世界替换后须重新获取。

## 领域动作

- MineRegion 开采一格，提供可选期望材料，返回前后材料、changed/blocked/notReady 和 Dropped 产物。缺失格先返回 NotReady，再比较材料条件。地面掉落槽用尽时保留地形并返回 LimitExceeded。右键回收火把使用 Collected，满包保留火把。[开采合同](../../.awtcontext/GlobalDoc/Items.md#开采与放置)
- PlaceMaterial 支持十四类资源的规范放置材料，检查空气、所有角色和设备占用，不覆盖水，不新增距离或模拟窗口限制。消耗一份映射资源；缺料返回 InsufficientItems，成功回执包含 Consumed。所有原生来源使用相同资源规则。库存合同与保存边界见[物品库存](../../.awtcontext/GlobalDoc/Items.md)。
- UseHeldItem 是玩家左键入口，携带点击时ItemRef和目标；执行时重新验证拥有／可用数量，再通过HandheldItem使用木棍或共享BlockItem。方块在身体前方一格放置。规则与独立构式身份见[手持物品合同](../../.awtcontext/GlobalDoc/HandheldItems.md)。
- ActivateProgram 仅供Debug／Driver工作台夹具，Input拒绝此绕过手持物的入口；核验当前 ProgramRef、连续目标、会话阶段、发射路径和既有额度；返回本次激活身份和当前运行数量。Empty/延迟程序成功时可以没有球。拒绝发射不会改变上次成功瞄准方向。
- InstallIntervention、InterveneAtDevice 仅由宿主世界意志身份提交，核验当前程序、资源版本、区域控制及目标设备版本。成功干预占用4个并发槽之一，结束归还；模型不消耗玩家库存。动作序号在安全提交边界分配，异步调度与离线演示见 [WorldWill](../../.awtcontext/GlobalDoc/WorldWill.md)。
- SelectWindStrategy 需要 Debug 能力；高度设置动作 SetWindBoundary 已移除，风域统一覆盖完整玩家模拟窗口。保留原有七策略；切换不自动改变GameSession全局暂停；没有通用属性写入接口。

GameAPI动作边界保留 int64 cell 和 [0,1) double offset；游戏内部连续位置为float厘米（见[单位合同](../WorldUnits.md)）。边界转换先保留整数格再处理局部小数，不经过绝对 double。边界拒绝非有限值、非法offset、不受支持的材料/枚举及超出当前 WorldPosition 能力的坐标；极端chunk预留给内部邻域和发射偏移。动作入口没有通用JSON写接口；外围模型协议只解析受限提案，由WorldWill构造获准动作。

所有新世界动作都在 Ready 且没有预算延期步时执行；验证顺序为调用者/epoch、去重、payload合法性、可写阶段、能力、局部前置条件和实际领域操作。材料编辑由World执行，角色/设备占用与库存成本由Gameplay组合；玩家与构式开采共用Mining规则。构式效果经FormulaWorldAdapter接入领域，同批先碰撞查询再提交的顺序保持。

2026-11-14起，风动作回执只返回后端种类，不再返回高度。新的WindConfigured事实不设置高度；旧事实的高度仍由知识编解码保留，JSON以legacyBoundaryY标注历史字段，不表示现行配置。

## 会话与界面

`Control` 提供暂停、单步、保存、重置、流式重试、恢复、下一世界生成器/seed、育圃场景及ClearRunning，返回 Applied/Saved/Replaced/Deferred/Failed/Rejected 和原因。显式Persistent会话的Save/Reset在PendingStep期间返回Deferred，不写盘或补步；默认Temporary会话不保存，Save返回Unsupported，Reset直接创建新世界。当前checkpoint/1保存完整多领域状态并兼容导入旧v2–v6世界元数据，见[保存边界](SessionSaveBoundary.md)。Control不属于离散动作去重协议，调用者显式重复控制会重新执行；世界意志身份不能调用此端口。

`ApplyProgram` 是依赖Formula的游戏适配入口，返回新ProgramRef或分析诊断，不依赖编辑草稿。Apply/Clear在预算等待期间拒绝，保留当前运行状态；Clear不触发后代，也不退还本帧已退休风额度。现存实例及延迟/命中后代保留原程序版本。

GameInput负责事件筛选、鼠标按住状态、按事件尺寸选格和请求转换，持续玩家移动意图仍按固定步采样，清理已施加输入经Session。F2 的 Terrain tools 可输入 Cell X/Y 后开采或放置，并显示最近的调试回执。风、保存、暂停、单步、生成设置和构式工具均使用对应端口。相机、草稿、面板、外观继续由各自模块管理。

### 鼠标按住与左键持续触发（2026-11-14）

`GameInput::IsMouseButtonHeld(button)`查询输入适配层保留的按住状态，接受全部鼠标键；松开事件先清状态，不受事件坐标、窗口尺寸或UI命中有效性的影响。`ClearMouseInputState`清鼠标，`ClearInputState`同时清键盘、鼠标和Session中已施加的移动意图；清理后必须重新按下，系统重复事件不能恢复状态。

左键在世界中按下立即触发一次；同帧`UpdateHeldMouse`不重复执行，后续按有效游戏帧时长累计，每0.1秒最多触发一次。保留不足一个间隔的余量，卡顿帧丢弃多余次数，非法或非正帧时长不推进计时。每次沿用同一世界动作分派，顺序为元素笔刷、设备放置、手持物使用；右键继续只在按下时执行。持续尝试仍受库存、占用、发射路径、额度和会话可写阶段校验，失败不绕过原有领域规则。

初次点击按事件自带的鼠标／窗口／帧缓冲快照解释；Application在主线程每帧采样最新鼠标快照，`Tick`在启动本帧模拟前调用`UpdateHeldMouse`，持续瞄准使用最新位置和尺寸。每次触发重新读取当前手持物，已排队的请求保留各自的ItemRef和目标。GLFW查询不进入游戏或模拟worker；模拟线程仍通过原有动作队列提交效果。

失焦、引擎挂起、UI键盘捕获沿用引擎的输入清理事件。Application在调试UI捕获鼠标时额外清理鼠标状态。游戏暂停、菜单、Tab／Escape／G、控制模式或工具切换终止持续触发。指针无效、离开窗口或移入原生背包、快捷栏或育圃指南也会终止长按，返回游戏区域后须重新按下。面板内按住后拖出不会启动世界动作，拖入面板不会改变快捷格或背包绑定。已经提交的效果和已排队的单次动作继续沿用原生命周期，不因松开而撤销。

M1.5已移除Session与PixelGame的可变World访问器、Session的可变Runtime访问器及旧公开控制/激活方法。World的GetMutableMap仅供内部Environment使用；测试与离线基准的特殊夹具由UnitTest/Support显式构建，生产目标不包含这些访问实现。GamePresentation作为内部友元仅维护快照发布的驻留请求与预算生命周期；Input/Debug通过公开只读引用观察，通过动作/控制端口修改。

## 失败语义

process源码先在独立编译器完成语法、类型和静态额度检查，失败不发布产物；GameSession::ApplyProcess只接受ProgramArtifact。全局暂停、预算等待、激活/实例/效果/风额度不足仍是可预期拒绝。执行、碰撞解析、效果提交、快照生成中发生的内部异常直接传播；不再标记Failed、清掉该根后继续游戏。已经提交的早先效果不回滚，发生内部错误后宿主不能继续使用该会话。PendingStep期间非法调用FormulaBridge::Step、碰撞引用已退休弹体及身份耗尽使用发布构建仍生效的检查，不能依赖assert。

保存、恢复与后台块I/O只处理文件系统错误、流I/O错误和明确的WorldStorageError（损坏存档或加载必需存储不足）。磁盘数据的非法配置在读取/恢复边界转换为存储诊断。生成器不变量、分配失败和运行器错误不再被宽泛std::exception捕获转换成StorageFailure；Reset中的清理与恢复保护仍会重新抛出原故障。应用生命周期通过Session::BeginFrame重置本帧额度；PixelApplication仅在显式持久会话的关闭请求阶段保存并裁决是否退出，默认临时会话直接接受关闭；GameEnd关闭WorldWill/模型并清理输入，不再次保存。

## 验证入口

`Pixel.InternalFailure.*`通过独立进程核验内部无效坐标、非法PendingStep推进和损坏会话状态会传播至terminate；同时检查特定诊断与终止码，Debug/Release均执行。编译断言保证Session公开World/Runtime为const引用、WorldMap写入口非公开。

`Pixel.Actions`覆盖三入口开采结果、玩家/水放置阻挡、缺失格优先级、材料前置条件、重复和淘汰、调用者/epoch替换、权限、非法坐标、预算等待、暂停激活、单步及旧程序隔离。既有Input、Session、FormulaGameplay、FormulaRendering与存储回归继续验证完整行为。

`PixelRuntimeSmoke --debug-ui-only`使用真实生产按钮验证Debug开采和放置，并验证完整窗口上的Coarse/Procedural/Hybrid/Empty切换、UI捕获和窗口重建；七种后端的窗口迁移由Pixel.Chunks/WindDomains覆盖；`--formula-only`验证真实Apply/Clear、版本隔离、输入捕获及GPU合成。执行结果以当前AWT任务日志为准，本文不替代测试报告。

当前`SetPaused`控制GameSession全局冻结，默认运行。暂停时世界修改及Apply/Clear返回`GamePaused`；保存/恢复/重置和显式完整单步仍可使用。Simulation不再提供独立暂停。
