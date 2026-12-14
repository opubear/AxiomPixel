# 物品、库存与开采资源合同

现状核对于 2026-11-18。本文正文描述当前规则，文末日期化结果是历史验证。 [构式、资源与背包系统](SystemsFormulaItems.md)

M4.3补充：真实设备现已接入原子建造/回收与煤槽转移，`Inventory::Destroy` 供拥有者销毁空容器；材料放置也检查设备占用。当前设备合同见 [Devices](Devices.md)，以下M4.2验证记录保留为该阶段历史证据。

GameSession 持有库存和地面掉落物。World 持有材料与环境，构式宿主按 Gameplay 的规则产出物品。已实现独立木棍、物理资源掉落、拾取和持久会话存档。

## 定义与身份

`Items/Item.h` 定义稳定物品 ID，包括 soil=1001、stone=1010、coal=1020、copper_ore=1030、iron_ore=1040、tungsten_ore=1050、gold_ore=1060、sand=1070、clay=1080、sandstone=1090、snow=1100、ice=1110、wood=1120、leaves=1130、torch=1140、wooden_stick=2001。定义版本均为 1。ID 独立于材料编号、纹理层与容器下标。`Definition` 对未知引用抛出逻辑错误，启动校验重复 ID/名字、空名字/版本和设备成本引用。

容器 ID 在一个 Inventory 内单调分配，属于当前会话；与物品语义 ID 分开。`ContainerRef` 是 `{Id, Version}`，不是内存指针。调用方必须保留所属 Session/epoch，不能跨库存或世界使用本地 ID。`Clear` 不倒退分配器；重置世界创建新的玩家背包 ID。ReservationId 另带 Inventory 所有者身份，跨集合、已释放、已消费或 Clear 后的 token 均不能再次消费。

## 角色初始背包

游戏启动时从 `PlayerProfiles.json` 读取 `DefaultProfile` 指向的配置。用 `PIXEL_PLAYER_PROFILE=normal ./run-debug.sh` 可单次覆盖，或修改文件的默认配置名后重启。可选调试预设 `debug` 在背包第 1 格放一根木棍、第 2 格放 1000 支火把，两者分别绑定快捷键 1 和 2。调试配置通过 `ShowDevelopmentPanels` 在启动时展示 F2/F4 面板。默认预设 `normal` 关闭两个面板，在背包第 15 格放 8 支火把，绑定快捷键 7。 [角色配置文件](../../Pixel/Content/PlayerProfiles.json)

每个角色的 `StartingInventory` 是物品列表，空列表表示空包。每项用 `Item` 引用已注册的物品名称，用 `Quantity` 设置正整数数量。`BagSlot` 从 1 到 42，可选的 `QuickSlot` 从 1 到 7，各自的格号在同一配置中唯一。每种堆叠物品占一格，每根木棍单列一项，数量为 1。木棍按背包格号顺序取得独立实例，各自携带默认构式。加载时校验物品名称、格号、数量、背包总容量和工具数量上限。

快捷键 1–7 初始按物品定义顺序分别绑定土料、石头、煤、铜矿、铁矿、钨矿、金矿。配置中的 `QuickSlot` 只覆盖指定的键，省略时沿用原绑定。例如石头放在背包第 42 格时仍可用键 2 选择，为这项填写 `"QuickSlot": 6` 后，键 2 和键 6 都引用这一份石头。 [原生背包与快捷栏](NativeInventoryUI.md)

新建世界时发放一次，按 R 会为新角色重新发放本次启动选定的物品。显式持久会话读档时恢复检查点里的库存、木棍身份和构式。即使切换角色配置，已在包内的木棍也只参与布局，读档后从地上拾起的木棍才触发自动装备。

直接构造 `GameSession` 并省略角色参数时，临时和持久模式采用构建时从同一份 JSON 收录的 `normal` 配置，有限测试世界从空包开始。调用方显式传入空配置也可创建空包。游戏启动入口始终读取磁盘上的角色配置。

## 数量、容量与预留

容量表示所有物品数量之和。玩家背包容量 4096。库最多 256 个容器、64 个同时存在的预留，每个栈最多一种已定义物品。数量为 uint32，求总和使用 uint64，预检容量后才转换。 [火把世界状态](LocalLighting.md)

`Inspect` 返回拥有值的快照，包含版本、容量、总数量和各物品 Quantity/Reserved；`Available = Quantity - Reserved`。数量包括已经预留的部分，预留不会腾出容量。快照不借用内部 map。

原生领域操作如下：

- `Add(ref, amounts)` 注入领域已经产生的物品，供开采及可信内容装配使用。
- `Transfer(sourceRef, targetRef, amounts)` 同时检查双方版本、来源可用量和目标容量；全部满足才转移整批物品。拒绝时双方数量、预留、版本都不变化。
- `Reserve(ref, amounts)` 为一批现有物料分配 token，整批缺料时不部分预留；预留数量不能被另一预留或转移使用。
- `Release(token)` 释放锁定数量；`Consume(token)` 扣除锁定物料；二者只能成功一次。token 完成不重新检查容器版本，因为其锁定份额已受保护，不应被无关入库或其他预留失效。

成功的增量操作提升受影响容器版本；失败不提升。空批次、零数量、重复物品项和同容器转移返回 InvalidAmount；未知请求物品返回 UnknownItem，过期版本返回 StaleVersion。可信内容引用错误与正常缺料/满包拒绝保持区别。分配失败及预检后不变量错误直接传播，不尝试恢复半提交游戏。

预留是宿主显式拥有的资源：后续 Devices 在空间等预检失败时 Release，全部预检成功后 Consume 并创建实体。当前没有通用跨域事务或自动回滚。转移和预留只作为 Items 的类型化原生 API；Session 对外仍只读暴露 Inventory，没有新增可变通道或外部传输协议。M4.3 在设备动作中接入这些能力。

## 开采与放置

`Gameplay/Actions/Mining` 是共同开采规则。每个成功开采的资源方块恰好生成一个掉落物，拾取计入一份库存。材料映射只确定物品类型。土、固定土和草皮对应 soil，石头和苔石对应 stone，矿石、沙、黏土、砂岩、雪、冰、树干和树叶对应各自的资源。空气、水、蒸汽、火和岩浆不可开采。规则放游戏层，World 不依赖 Items。

Input、Debug、Driver 的 MineRegion 与玩家构式挖掘在同一次提交中移除材料并释放地面资源。MaterialResult 用 Dropped 表示产物，拾取增加玩家库存。重复请求重放原回执，无重复产出。手动回收已放置的火把仍使用 Collected 并检查背包容量。

左键通过统一手持接口使用当前方块。PlaceMaterial 支持 14 种规范材料，各消耗一份对应资源。先检查地形和角色占用，再预留资源、放置并消费。缺料时返回 InsufficientItems。三个原生入口适用同一规则。

圆形构式按 `(y,x)` 遍历并逐格提交。每个成功格释放一份物品，掉落容量不足时未发料格保留。MineRegion 返回 LimitExceeded，构式在全部因容量失败时返回 Capacity，部分成功仍为 Applied。满背包影响拾取，运动与拾取见[掉落合同](HandheldItems.md#掉落容量与提交)。

天然源和固定测试装置使用环境挖掘，仅移除可开采材料。独立 FormulaBridge 默认沿用环境挖掘，生产 GameSession 为玩家承载者绑定地面掉落记录。真实设备的煤料仍由宿主支付，构式 credits 仍按实例计算。

## 木棍与手持物品

木棍按独立实例持有ProgramArtifact，方块共享BlockItem行为并保留简单材料数据。CreateStick、TransferInstance、SetFormula维护实例所有权、容量和版本；普通Add／Reserve只接受资源栈。木棍掉落、资源拾取、UI 绑定和存档迁移统一在[手持物品合同](HandheldItems.md)。

## 设备建设成本与阶段边界

`Gameplay/Construction/DeviceCosts.h` 给首个 WindEmitter 定义 v1 成本：4 stone + 2 copper_ore。成本属于游戏建设规则，Items 只处理物品批次。CPU 场景验证开采到这些物料、整批预留、取消返还、消费以及第二次缺料不部分扣除；该句对应 M4.2 的成本验证范围；当前可建造实体、补煤与回收已接入，见[设备合同](Devices.md)。

M4.6已保存容器ID/版本/容量、物品语义ID与版本、数量和身份高水位。恢复重新分配预留Owner，旧token失效。预留只存在于同步动作内部，捕获时有未完成预留直接报告内部阶段错误。 [一致检查点](Checkpoints.md) [有授权的库存观测](GameplayObservation.md)

## 验证入口

`Pixel.Items` 单独链接 PixelItems，覆盖整批转移、容量与缺料拒绝不修改、双方版本、预留隔离/释放/消费、重复 token、跨 Inventory token、Clear、UINT32_MAX 数量、内容错误、容器/预留上限。

`Pixel.InventoryGameplay` 覆盖三个原生入口的材料映射、上抛和停滑、暂停、空中存档、拾取、满包、去重、构式挖掘、容量上限和圆形部分成功次序。玩家路线由 `Pixel.Input` 和 `PixelRuntimeSmoke --garden-play-only` 验证。

以下为早期库存实现的历史验证。

2026-10-23，独立验证 Subagent 执行 `cmake -S . -B build-cpu -DAXIOM_BUILD_RUNTIME=OFF`、`cmake --build build-cpu -j6` 和 `ctest --test-dir build-cpu --output-on-failure -j4`，CPU/mock 全量 73/73 通过（46.03 秒）。生产代码此后未改；最终只补强 GPU 测试夹具和文档。

`cmake --build build --target Pixel PixelRuntimeSmoke -j6` 成功。Apple M5/macOS 沙箱内首次运行无法连接窗口服务，结束该测试进程后在沙箱外执行。首轮 GPU 在 UI 旧夹具未提供土料处失败，补齐来源后完整 `PixelRuntimeSmoke` 退出 0：材料、背景、风、游戏点击/移动、F1、构式、ImGui及两轮 resize/minimize 生命周期均通过。之后补强 UI 捕获夹具，重新构建并执行最终 `PixelRuntimeSmoke --debug-ui-only`，退出 0。该最后修改只涉及 UI 夹具，CPU及其他GPU段结果仍适用。Vulkan validation layer 不可用；未运行 Release/sanitizer，未修改引擎或重跑 AET。

独立 Review 重跑 Items、InventoryGameplay、Actions、FormulaGameplay、Input，5/5 通过，并用临时独立程序检查预留期间转移剩余物料、无关入库、交错预留及消费/释放守恒。发现一项 P2 测试覆盖退化：空背包会令泄漏到游戏的 UI 点击因缺料失败，掩盖输入捕获错误。已在首次 UI 操作前真实开采供料，并在 UI 字段编辑及每个风策略切换后检查完整库存快照不变；outside click 消费同一份土料。审查者复核关闭 P2，无新增问题。另将“满包不增加提交”明确限定于 MineRegion，保留构式激活自身的提交语义。`git diff --check` 与 AWT `check` 通过。
