# Mod 谱面（.dsc）BPM 自动提取、磁盘增量缓存与当前难度优先展示方案

> 状态：已完成并随 v1.3.8 发布
> 关联文档：[SONG_METADATA_AND_SORTING_PROPOSAL.md](SONG_METADATA_AND_SORTING_PROPOSAL.md)
> DSC 指令表依据：ReDIVA `src/KKdLib/dsc.cpp`（MIT License, Copyright (c) 2024 korenkonder，107 条 FT opcode）

---

## 1. 背景与目标

`DivaInGameSearch` 在 `v1.3.6 / v1.3.7` 中已引入 `data/song_metadata.toml`（256 首官谱发布日期与 BPM）与用户覆盖文件 `song_metadata.toml`，但玩家安装的大量 Mod 曲包（如 F2nd、X、Starbeat、Misaki & Max、Megpoid、Retro Charts 等）默认没有 BPM 数据，需要手动填写。

本方案解决三个核心问题：
1. **高准确度自动提取**：直接解析磁盘上的 Mod `.dsc` 谱面脚本，按「风格 × 难度」自动计算每个谱面的有效流速 BPM（含变速区间 `min~max`）。
2. **启动零重复计算（磁盘增量缓存）**：落盘缓存文件 `dsc_bpm_cache.tsv`，记录每个 `.dsc` 的文件大小与修改时间戳；下次启动或刷新曲库时，仅对新增或发生更新的 `.dsc` 增量解析，已有文件直接命中缓存。
3. **当前选中难度优先展示与排序**：不同难度可能存在提速、降速或变速差异；在顶部「含有难度」为「全部难度」时，BPM 列与 BPM 排序优先跟随玩家当前选中的难度（`currentDifficulty`），该曲无此难度时再平滑回退到常规主难度顺序。

---

## 2. 算法调研与实测对比

在实施前，对本机已解包的 **1,049 份官谱 `.dsc`** 与 **6 个 Mod 曲包的 451 份 `.dsc`** 进行了全量扫描，并以 `data/song_metadata.toml`（256 首官谱手工统计表）作为真值对账，得到以下实测结果：

| 算法路线 | 口径 | 实测样本 | 精确命中率（±1.5~2 BPM） | 结论 |
| --- | --- | --- | --- | --- |
| 读取 `pv_db.txt` 的 `.bpm` | 原曲参考值 | 256 首官谱 | 40.2%（103/256） | 官谱与 Mod 均大量复制模板（如 `150` / `183` / `138`），不可信 |
| **主算法：解析 `.dsc` 的 `BAR_TIME_SET` + `TARGET_FLYING_TIME`** | **谱面有效流速 BPM** | **1,041 份官谱难度** | **区间全对 98.2%（1,022/1,041）**<br>**主流速命中 99.1%（1,032/1,041）** | **最终采用**：100% 覆盖、与游戏读谱手感与官谱表口径完全一致 |
| 纯 Note 众数间隔（IOI Histogram） | 原曲音乐 BPM | 225 首恒速官谱 Ex | 84.0%（189/225）<br>含倍频 96.9%（218/225） | 29 首存在 `2x / 0.5x` 倍频歧义；仅作无流速指令 `.dsc` 的极端兜底 |
| 纯 Note 最快间隔（p5） | 原曲音乐 BPM | 225 首恒速官谱 Ex | 77.8%（175/225） | 局部 12 分 / 24 分三连音连打易将结果拉偏 3:2（14 首误判） |
| Note 网格拟合 + 飞行时间倍频消歧 | 原曲音乐 BPM | 225 首恒速官谱 Ex | 91.1%（205/225） | 无法反映谱师主动提速/降速（如 Packaged ExEx 原曲 125 提速至 150） |

> 补充发现：实扫 1,049 份官谱 `.dsc` 与 451 份 Mod `.dsc` 全部 0 报错解析，其中官谱 335 份使用 `BAR_TIME_SET`、714 份使用 `TARGET_FLYING_TIME`，覆盖率 100%；同时反向定位到手工表个别笔误（如 `pv_092 Starduster` Ex 实为 `100~164` 而非 `205~250`，`pv_066 Just Be Friends` Easy/Normal 实为 `128` 而非 `160`）。

---

## 3. 核心解析与 BPM 计算算法（`src/dsc_bpm.h` / `src/dsc_bpm.cpp`）

### 3.1 二进制 `.dsc` 流式解析
- 采用 ReDIVA `dsc_ac_func[]` 的 107 条 FT opcode 长度表（`0..106`，区分 `lengthOld` 与 `length` 两套参数个数）。
- 文件首 32 位无符号字 `>= 0x10000000u` 视为签名；签名 `>= 0x10101514u` 启用新参数长度表，否则启用旧表。
- 单遍线性扫描（上限 16 MiB），遇到 `END (0)` 正常结束，不构造完整事件数组，单文件内存开销极低。
- 仅关注 5 条指令：`TIME (1)`、`TARGET (6)`、`BAR_TIME_SET (28)`、`TARGET_FLYING_TIME (58)`、`PV_BRANCH_MODE (65)`。

### 3.2 主算法：谱面有效流速提取
1. 维护当前 `time10us`、`branch`（0=全局，1=失败分支，2=成功分支）、`curFlyingMs`、`curSource`、`curBarBpm`。
2. 遇 `BAR_TIME_SET(bpm, bpbMinus1)`：`ts = bpbMinus1 + 1`，若 `bpm > 0 && ts > 0`，记录 `curBarBpm = bpm`、`curFlyingMs = 60000.0 * ts / bpm`。
3. 遇 `TARGET_FLYING_TIME(ms)`：若 `ms > 0`，记录 `curFlyingMs = ms`、清除 `curBarBpm`。
4. 遇 `TARGET(type, ...)`：
   - 跳过失败分支（`branch == 1`），同一 `time10us` 多押仅计 1 次音符事件；
   - 计算当前有效流速 BPM：`BarTimeSet` 直接取 `curBarBpm`，`TargetFlyingTime` 取 `240000.0 / curFlyingMs`；
   - 过滤非法值（仅接受 `[20, 1000]`），按 `0.5 BPM` 步长分桶累计音符事件数与 BPM 总和；
   - 同时记录非连滑音符（`type != 15 && type != 16`）的命中时刻 `hitMs = time10us * 0.01 + curFlyingMs`，供极端兜底算法使用。
5. **首音符 / 偶发噪声过滤与区间格式化**：
   - 过滤同时满足 `count <= 2 && count / totalNotes < 0.01` 的极少数孤立桶（消除类似 `深海少女 ExEx` 第 1 颗音符受格式限制落回原速的干扰）；若全被过滤则退回全部桶。
   - 取有效桶的 `minBpm`、`maxBpm` 与音符数最多的 `dominantBpm`：
     - 数值格式化：距最近整数 `<= 0.25` 取整数（消除整数毫秒 `TARGET_FLYING_TIME` 量化抖动）；否则距最近 `.5` 步长 `<= 0.12` 保留 1 位小数；其余取最近整数。
     - 若 `maxBpm - minBpm <= 1.0`，输出单值 `dominantBpm`；否则输出 `min~max`（若格式化后两端相同仍输出单值）。

### 3.3 极端兜底算法：Note IOI 众数估算
若某份特殊自制 `.dsc` 既无 `BAR_TIME_SET` 也无 `TARGET_FLYING_TIME`（但包含 `>= 20` 颗有效音符），对去重（间隔 `>= 5ms`）后的命中时刻计算相邻间隔 IOI（`[25, 2000]ms`），以 `3ms` 分箱统计众数，取众数箱 `±6ms` 均值 `modeMs`，换算 `30000.0 / modeMs` 并倍频折叠至 `[100, 210]` BPM。

---

## 4. 磁盘增量缓存架构（`dsc_bpm_cache.tsv`）

将缓存纳入既有三层防覆盖架构的 **Layer 3（运行态持久化层）**：
- **文件路径**：Mod 根目录 `dsc_bpm_cache.tsv`（不打入发行包 ZIP，`update-deployment.ps1` 保护不覆盖；删除后自动重建）。
- **文件格式**（UTF-8，TAB 分隔，避免 Windows 路径反斜杠、空格与引号转义问题）：
  ```text
  # DivaInGameSearch DSC BPM cache (auto-generated). Safe to delete to rebuild.
  version=1
  <file_size_bytes>\t<last_write_time_ticks>\t<bpm_text>\t<normalized_path_utf8>
  ```
- **增量更新策略**（随 `LoadCatalog()` 在后台线程执行，帧回调零 I/O）：
  1. 启动/刷新曲库时先加载现有 `dsc_bpm_cache.tsv`（版本不符或损坏则忽略重建）。
  2. 对所有磁盘上实际存在的待扫 `.dsc` 文件，通过 `file_size` 与 `last_write_time` 查缓存：
     - **完全一致**：直接复用 `bpm_text`，零文件内容读取、零解析；
     - **新增或已修改**（例如玩家安装了新曲包，或 Mod 作者更新了谱面）：仅解析发生变化的 `.dsc`，更新内存条目并置 `dirty = true`。
  3. 同步剔除本次曲库中不再引用的过期路径条目（防止卸载 Mod 后缓存残留膨胀）。
  4. 仅当 `dirty == true` 时，经 `.tmp` 临时文件 + `MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` 原子替换落盘。

---

## 5. 四层 BPM 优先级与当前选中难度联动

### 5.1 数据模型扩展
- `Chart`（`src/core.h`）：新增 `BpmValue dscBpm;`，天然按 `[style][difficulty]` 隔离，自动支持 New Classics 的 `CONSOLE` / `MIXED` 独立 `.dsc` 谱面。
- `SongMetadata`（`src/core.h`）：新增 `std::array<bool, 5> userBpmOverride{};`，明确区分用户手写覆盖与内置官谱表。
- `Query`（`src/core.h`）：新增 `int preferredDifficulty = -1;`，供 BPM 排序在「全部难度」模式下与 UI 当前选中难度保持一致。

### 5.2 单谱面解析优先级（`ResolveChartBpm(song, style, diff)`）
1. **用户覆盖层**（根目录 `song_metadata.toml` 显式填写的 BPM）：最高优先级，永不被覆盖；
2. **内置官谱表**（`data/song_metadata.toml`）：在街机风格（`style == 0`）优先于磁盘 `.dsc`（防止视觉补丁 Mod 替换官谱 `.dsc` 破坏官方统计口径）；
3. **谱面 `.dsc` 自动提取层**（`chart.dscBpm`）：覆盖全部 Mod 曲包及 New Classics `CONSOLE` / `MIXED` 谱面；
4. **内置官谱表兜底**：非街机风格且无独立 `.dsc` 时回退使用 `song.metadata.bpm[d]`。

### 5.3 当前选中难度优先展示与排序（`ResolveSongBpm(song, style, filterDifficulty, preferredDifficulty)`）
1. 若顶部「含有难度」下拉框筛选了具体难度（`0..4`）：严格展示并排序该筛选难度的 BPM；
2. 若筛选为「全部难度」（`-1`）：
   - **优先展示并排序当前选中难度**（`view.currentDifficulty`，打开面板时同步自游戏当前难度，左右键或点击难度按钮时实时联动）；
   - 若某首歌曲在当前风格下**没有**该选中难度（或该难度无 BPM），则按 `Extreme(3) → Hard(2) → Normal(1) → Easy(0) → ExExtreme(4)` 顺序平滑回退到首个可用且有 BPM 的难度。
3. 当用户正按 BPM 排序且处于「全部难度」模式时，切换当前选中难度会自动触发后台重排；未按 BPM 排序时仅实时刷新列展示，零额外排序开销。
4. BPM 单元格悬停 Tooltip 按当前 `style` 展示所有存在差异的可用难度 BPM 明细（包含 `.dsc` 自动提取结果）及 `note` 备注；表头 Tooltip 三语文案同步说明支持自动从 Mod `.dsc` 读取并缓存。

---

## 6. 变更范围与验证清单

- **新增文件**：`src/dsc_bpm.h`、`src/dsc_bpm.cpp`、`design/DSC_BPM_EXTRACTION_AND_CACHE_PROPOSAL.md`
- **修改文件**：`CMakeLists.txt`、`src/core.h`、`src/core.cpp`、`src/song_metadata.h`、`src/song_metadata.cpp`、`src/catalog.cpp`、`src/ui.cpp`、`locales/{zh-CN,en,ja}.toml`、`scripts/update-deployment.ps1`、`tests/tests.cpp`、`tests/view_check.cpp`
- **自动化验证**：
  1. `tests/tests.cpp`：验证 `BAR_TIME_SET`、`TARGET_FLYING_TIME`、变速区间、首音符噪声过滤、失败分支忽略、无指令 Note IOI 兜底、`dsc_bpm_cache.tsv` 缓存命中与修改时间失效重扫、四层优先级覆盖以及当前难度优先解析与排序；
  2. `tests/view_check.cpp`：验证切换 `currentDifficulty` 时 BPM 展示与 BPM 排序联动；
  3. `scripts/build.ps1` 全量 Release 构建 + `ctest` 全项通过（含文案硬编码检查）；
  4. 运行 `CatalogCheck` 实测本机真实游戏目录全量曲库（含首次冷扫描耗时 + 二次热缓存命中耗时与 Mod 曲包 BPM 覆盖率）。
