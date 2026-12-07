# 原生菜单搜索定位的两条实现路线

更新：2026-10-29。本文记录歌曲定位的核心流程，并作为后续模型、服装 Module、发型与饰品定位研究的入口。这里的“定位”指让原生菜单高亮目标；它不等于开始演奏、确认装备或保存配置。

## 结论与验证边界

1.0.0 实机验证：直接路径已确认同曲极限→EX 极限、简单→困难，以及换曲同时切换难度；实际歌曲和难度均达到目标，记录的菜单保持 5/6、控制 1。测试以街机风格为主。原始日志与截图保留在非公开开发记录中；预览封面和作者信息可能滞后，不能把定位成功等同于全部预览同步。

两种参考采用不同路线：QuantumSwitch 通过菜单退出、重新进入触发选曲恢复；MikuMikuSwitchPlugin 的 SongQuickJump 在原选曲对象上重建列表、刷新筛选并定位。经过播放列表状态不是搜索定位的必要条件。

| 路线 | 当前证据 | 尚未证明的部分 |
| --- | --- | --- |
| 菜单切换后恢复目标 | 受控工具已完成两次真实歌曲定位，其中一次使用与 DLL 共用的 Selector；有实际菜单读回与游戏截图 | 完整搜索 DLL 的鼠标、输入隔离及全部风格、难度组合仍需回归 |
| 当前界面调用原生列表函数 | PC 源码、对象、构建与自动测试已核对；实际游戏确认成功，DLL 日志验证同曲切难度及换曲切难度，已保存截图与只读采样 | 其他风格、更多曲包、预览资源同步和长期回归仍待验证 |

当前游戏适配优先采用直接路径；直接路径失败时不自动退回菜单切换，以免再次意外进入播放列表。菜单路线保留为研究记录和独立受控验证路径，不代表产品中已有两种可切换模式。

## 来源与复现入口

| 参考 | 固定提交 | 关键文件 |
| --- | --- | --- |
| [QuantumSwitch](https://github.com/Snapmali/QuantumSwitch) | 1001c43d67833b750f2a21def8c112c7b476f9aa | third_party/reference/QuantumSwitch/backend/app/core/song_selector.py |
| [MikuMikuSwitchPlugin](https://github.com/lsmsmx/MikuMikuSwitchPlugin) | 04d3f174dc62615a1178b914e3a4ded87665b98c | third_party/reference/MikuMikuSwitchPlugin/source/program/overlays/SongQuickJump.cpp，ProcessJumpLogic |
| [NewClassics PC](https://github.com/mrcloverthecoder/nc) | c41d4f1c7113ff44dbc7afb888803ea252e201f6 | third_party/reference/NewClassics/src/ui/pv_sel_switch.cpp、pv_sel.h、pv_sel.cpp |

参考目录只读，不作为运行时依赖。QuantumSwitch 为 AGPL-3.0，Switch 参考附 GPL-2.0 文本，NewClassics 为 MIT；后续复用须同时维护来源和许可记录。

## 路线一：通过菜单生命周期重新装载选曲

QuantumSwitch 的标准切换依次请求进入 PV 菜单、等待约 100 毫秒、写入歌曲与难度等恢复数据、请求返回选曲。它借用了菜单初始化读取恢复缓存的行为，并非仅改一个 PVID 就能移动当前高亮。

运行时观察必须同时记录 current、next、command，不能只拿单个数字命名页面：

| 阶段 | current / next / command | 行为 |
| --- | --- | --- |
| 普通选曲稳定 | 5 / 6 / 1 | 核对真实当前歌曲、难度和模式后接受请求 |
| 请求准备 | 写 next=6、command=2 | 请求进入中间菜单 |
| 播放列表稳定 | 6 / 7 / 1 | 这是该协议的正常中间状态，不应判为异常而取消 |
| 返回请求 | 写目标难度、PVID、排序及全曲筛选，再写 next=5、command=2 | 由选曲初始化消费恢复数据 |
| 普通选曲恢复 | 5 / 6 / 1 | 连续读回实际高亮、难度、风格一致，才报告成功 |

在验证环境采用跨帧状态机等待真实状态，不在游戏帧回调中 Sleep。需要超时、重复请求约束和失败恢复；恢复原歌曲成功不能误报为目标歌曲成功。中间状态短暂可见，流程中断则可能停在播放列表，这正是之前故障的来源之一。

实际验证记录：

- Step Forward，PVID 438，困难：受控协议完成定位，画面等级 7.5。
- 千本桜 F edition，PVID 637，困难：由与 DLL 共用的 Selector 完成受控定位。
- tests/controlled_switch.cpp：外部受控实验入口；其 RemoteMemory 路径验证的是菜单路线，不是进程内原生函数调用路线。

## 路线二：当前选曲对象上重建列表并高亮

Switch 的 ProcessJumpLogic 设置当前难度和列表引用，调用 CreateSortedPVList，然后设置目标 PVID、全曲分组和排序上下文，调用 ChangeSortFilter。它没有请求切换顶层菜单。该参考片段把难度固定为 EXTREME，不能直接视为已支持任意难度的通用实现。

PC 适配依据 NewClassics 的 PC 源码重新确认布局和入口，不能复制 Switch 的地址与偏移。当前实现流程是：

1. 核对游戏构建、稳定普通选曲状态、选曲任务对象和内部字段一致性。
2. 设置目标风格、难度与 EX edition，选定对应列表以及当前排序方式的全曲分组。
3. 调用原生列表重建函数，让实际已加载歌曲及 NewClassics 风格过滤参与处理。
4. 在生效列表中按稳定 PVID 查找目标，将身份映射到当前列表索引；不存在就拒绝，不能使用搜索结果行号。
5. 设置目标和筛选上下文，调用原生筛选刷新，再次查找目标，调用原生列表高亮入口。
6. 后续跨帧核对真实高亮、难度、风格与菜单状态；函数返回或缓存写入成功均不等于定位成功。

已核查 PC 函数 RVA（相对于模块基址，仅适用于已核查构建）：

| 函数 | RVA | 用途 |
| --- | --- | --- |
| CreateSortedPVList | 0x6F3100 | 重建排序列表，保留已安装 NewClassics 的 hook 链 |
| ChangeSortFilter | 0x6F2F40 | 刷新当前分组、筛选及列表状态 |
| PVListSetSelectedIndex | 0x217500 | 设置原生列表高亮索引 |

对象入口为 *(base + 0xCC5EF18)。当前 PC 布局核对值：SelPvList 位于对象 +0x25930，排序列表数组 +0x25EE8，当前列表引用 +0x261E8，排序模式 +0x262C0，难度 +0x262C8，edition +0x262CC，任务 PVID +0x262A4。列表槽位计算为 8×排序模式 + 2×难度 + edition。PvData 大小在验证环境 PC 为 0x48，不能沿用 Switch 的 0x40。

对象与函数入口经过静态源码和只读运行字段交叉核对；实现见 src/game.cpp 的 DirectSelect。原始调试记录不随发行包公开。代码页可执行和结构值合理只能作为调用前检查，不能单独证明函数语义或运行时安全。

风格同样要区分“保存的偏好”与“当前真正选中的选项”。早期通过扫描 `NewClassics.dll` 私有 `GSWindow` 字节码读写偏移的方式在 NC 升级时极易失效（1.0.0 曾因此导致主定位被禁用，1.3.2 已移除）。当前可复用的跨版本方案（1.3.5 实机验证，NC 1.2.0 + 普通 Switch 选曲页）完全不依赖 `NewClassics.dll` 内部结构：

1. **真实风格读回**：惰性调用 `NewClassics.dll` 公开导出的 `GetStateGameStyle()`（C ABI，返回 `0=ARCADE / 1=CONSOLE / 2=MIXED`），并将 `s.style` 纳入快照稳定性判定，兼容任意 Mod 加载顺序。
2. **原生风格切换触发**：对游戏本体已核查构建的 `IS_IsButtonTapped`（`rva::kInputIsButtonTapped = 0x2AB260`，来源 `[NC]`）安装链式 Detour；仅在跨风格切换阶段向 New Classics 的 `GSWindow::Ctrl()` 原子注入一次按键号 `92`（F7），让 NC 原生完成选项轮换、右上角「游戏风格」动画更新、`ChangeSortFilter` 列表重建、`nc::GetSharedData().pv_sel_selected_style` 同步以及 `SetGlobalStateSelectedData` 刷新。若该 Detour 安装失败，不影响街机风格主定位。
3. **跨难度前置刷新**：切风格前必须先写入目标难度、edition 与全曲分组并调用 `CreateSortedPVList`，让 NC 重新统计目标难度下的 `song_counts` 并刷新 `GSWindow` 可用选项列表；否则在当前难度不含目标风格谱面时，注入 F7 会因 `IsToggleable()` 为假或选项缺失而无效。
4. **跨帧推进与收敛**：`Selector` 新增 `Phase::SwitchStyle`，最多尝试 3 次 F7（对应最多 3 种风格），每次等待主帧刷新 `GetStateGameStyle()`；确认 `s.style == request.style` 后再提交 `DirectSelect` 并经连续 3 帧核对 `visiblePvid`、`visibleDifficulty` 与 `style` 全部一致。未检测到 NC 或 3 次尝试仍未命中目标风格时安全中止并清理待消费标志。

已验证边界：NC 1.2.0 下普通选曲界面街机↔家用机（CONSOLE）跨风格自动切换与高亮已由用户实机确认；Future Tone（`PVselPS4`）UI 模式及无 NC 环境的回归仍待补充实机记录。

## 本次排错留下的通用规则

- 请求缓存、菜单真实高亮、演奏对象、已保存偏好可能各自保留不同内容。选曲时演奏对象 PVID 为 -1；上次请求仍为 728，也不能证明菜单仍高亮 728。
- 实际菜单 PVID 曾随 Tell Your World → 爱言叶由 638 → 48；用户切换到困难后实际难度由 3 → 2。这类有已知操作的对照比静态字段看起来合理更可靠。
- current 与 next 在稳定时可能不相等；中间状态是否合法取决于完整流程与阶段。
- 原生函数可能要求特定线程、对象生命周期、筛选与列表上下文，不能只找到函数地址就从任意线程调用。
- 实机验收同时保留前后截图、连续读回和请求日志。当前备用截图工具 tests/native_capture.cpp 已通过 GDI/PrintWindow 取得游戏画面；截图接口超时不应被当作只能靠猜的理由。

## 对模型、服装定位研究的反哺

可以迁移的是研究方法，歌曲地址、状态值和函数不能直接迁移。服装方面继续遵循 MODULE_SEARCH_FEASIBILITY.md 的当前人物、目标槽位及原生定制页面边界。

| 候选路线 | 服装研究需要找什么 | 证明条件 |
| --- | --- | --- |
| 优先：原界面定位 | 当前人物与槽位的生效列表、Module ID 到当前索引的映射、原生定位与预览刷新调用 | 原生高亮准确、人物槽位不变、预览正确；确认装备与保存另行验证 |
| 备选：通过生命周期刷新 | 原生菜单进入/返回时消费的恢复项、必要的角色与筛选上下文、可恢复的菜单过渡 | 先通过只读操作对照或调用跟踪证明刷新机制，才做受控实验；失败能回到原页面和原项 |

后续最小研究步骤：

1. 在同一人物、同一槽位手动高亮两个已知 Module ID，只读记录列表索引、预览项、已装备项，辨认哪些字段随操作改变。
2. 跟踪原生上下选择、筛选和预览的调用，优先确认可在现有页面定位的入口。
3. 若直接入口难以复用，再研究返回/重进页面是否读取恢复项；不能预设一定存在与歌曲相同的绕路协议。
4. 只测试定位和预览后，再独立研究确认装备、共通/当前曲配置及持久化。搜索定位不得静默替用户写存档。
5. 用截图与独立字段读回验证角色、槽位、Module ID；离开页面或切换槽位即使旧请求失效。补测 Mod 高编号、隐藏/未解锁项以及发型绑定。

“模型”若指服装 Module，可以沿此路线研究；若指底层渲染模型或资源对象，仍需另找资源与预览生命周期。可搜索名称或拥有资源 ID，并不自动意味着存在可安全调用的原生菜单选中接口。
