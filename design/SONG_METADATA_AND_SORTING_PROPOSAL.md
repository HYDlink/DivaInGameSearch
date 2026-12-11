# 歌曲元信息（发布日期 / BPM）、全表头排序与配置分层防覆盖方案（v1.3.6 Proposal）

> 状态：待审阅确认后实施  
> 目标版本：`1.3.5` → `1.3.6`  
> 数据源：`官谱BPM与公开时间顺统计_fix4.xlsx`（由 hiki8man 提供，256 首官谱，PV ID 1–832）

---

## 1. 背景与目标

本次 `1.3.6` 小版本聚焦歌曲检索体验与工程配置体系升级，包含四项核心改动：

1. **新增「发布日期」与「BPM」两列**：插入在 `曲名 / 别名 · 来源` 与 `EASY` 之间，表格由 7 列扩展为 9 列；预装转换自官方统计表的 256 首官谱数据，并支持用户自定义覆盖与补充自制谱。
2. **全表头三态点击排序**：移除顶部「排序：」下拉框，所有 9 个表头均支持 `默认 → 升序 → 降序 → 默认` 循环排序；无论升序或降序，缺失当前排序列数据的曲目一律排在末尾。
3. **排序与筛选状态记忆**：独立保存用户的歌曲排序（列 + 方向）、曲包筛选与难度筛选到 `ui_state.ini`，下次启动游戏打开面板时自动恢复。
4. **发版防覆盖分层架构**：将「发行包内置只读默认层」「用户可写覆盖层」「运行态记忆层」彻底分离，发行包 ZIP 不再包含任何用户可写配置文件（含 `settings.ini`），玩家覆盖解压升级新版本时不会冲掉个人设置、自定义元数据或状态记忆。

---

## 2. 三层配置与数据防覆盖架构

| 层级 | 文件路径（相对于 Mod 根目录） | 是否打入发行包 ZIP | 升级覆盖行为 | 用途 |
| --- | --- | --- | --- | --- |
| **Layer 1：内置只读数据 / 默认模板** | `data/song_metadata.toml`<br>`settings.default.ini` | **是** | 安全覆盖更新 | 预装 256 首官谱发布日期与 BPM；`settings.default.ini` 作为默认配置参考与首次生成源 |
| **Layer 2：用户可写配置与覆盖层** | `settings.ini`<br>`song_metadata.toml`<br>`song_aliases.toml`<br>`module_names.toml` | **否** | **永不覆盖** | `settings.ini` 首次运行若不存在则从 `settings.default.ini`/内置默认值生成；`song_metadata.toml` 首次运行自动生成带注释空模板，按 PVID 覆盖或补充内置数据 |
| **Layer 3：运行态状态记忆层** | `ui_state.ini`<br>`favorites.txt` | **否** | **永不覆盖** | 程序后台自动原子读写；记录歌曲排序状态、曲包筛选、难度筛选及收藏 |

### 关键迁移与兼容性保障

- **老用户无痛升级**：老用户目录中已存在 `settings.ini`；由于新版 ZIP 不含 `settings.ini`，直接解压覆盖整个 `DivaInGameSearch` 目录时，原有快捷键、主题、缩放、语言、HDR 设置全部完好保留。
- **新用户开箱即用**：首次启动加载插件时，若根目录缺少 `settings.ini`，优先复制 `settings.default.ini`（若该文件也缺失则由代码写出内置默认文本），再执行 `ReloadStyle()`；随后在 `LoadCatalog` 时自动生成根目录 `song_metadata.toml` 空模板（若不存在）。
- **部署与打包脚本同步更新**：
  - `scripts/package.ps1`：白名单新增 `data/song_metadata.toml`、`settings.default.ini`，移除 `settings.ini`，并将产物版本号升至 `1.3.6`。
  - `scripts/deploy.ps1` / `scripts/update-deployment.ps1`：同步更新文件列表与版本号 `1.3.6`，保留原有 `settings.ini`、`favorites.txt`、`song_metadata.toml`、`ui_state.ini` 不被覆盖。

---

## 3. 数据转换脚本与元信息 Schema

### 3.1 离线转换脚本

新增 `scripts/convert_song_metadata.py`（函数与参数含完整中文注释），从 `官谱BPM与公开时间顺统计_fix4.xlsx` 的 `BPM` 工作表生成 `data/song_metadata.toml`：

- **输入列映射**：
  - `ID` → PVID（整数键，如 `[song.42]`）
  - `公开时间` → `release_date = "YYYY-MM-DD"`（缺失则省略；PV 67、68 无日期）
  - `公开时间（ExEx）` → `exex_release_date = "YYYY-MM-DD"`（122 首有值，缺失则省略）
  - `Easy` / `Normal` / `Hard` / `Extreme` / `ExExtreme` → 过滤 `None` 与 `"废弃谱面"`：
    - 若所有有效难度值完全一致：写入简写 `bpm = "175"`（减小体积、便于阅读）
    - 若各难度存在差异（76 首）：写入分难度表 `bpm_easy` / `bpm_normal` / `bpm_hard` / `bpm_extreme` / `bpm_ex_extreme`（字符串形式保留原精度，如 `"169.37"`、`"133~267"`）
  - `额外说明` → `note = "..."`（126 条，换行转义为 `\n`，用于 BPM 单元格 Tooltip）
- **生成示例（`data/song_metadata.toml`）**：
  ```toml
  # 由 scripts/convert_song_metadata.py 自动生成，随版本更新覆盖。
  # 如需修改或为自制谱补充数据，请编辑 Mod 根目录的 song_metadata.toml。

  [song.1]
  release_date = "2010-01-08"
  exex_release_date = "2014-07-17"
  bpm = "175"

  [song.42]
  release_date = "2010-09-09"
  exex_release_date = "2015-03-19"
  bpm_easy = "200"
  bpm_normal = "200"
  bpm_hard = "200"
  bpm_extreme = "133~200"
  bpm_ex_extreme = "133~267"
  note = "..."
  ```

### 3.2 用户覆盖文件（`song_metadata.toml`）

- 首次运行由 `ApplySongMetadata()` 在 Mod 根目录自动创建（若不存在），采用三语对应头注释（写入 `locales/*.toml`），复用 `src/user_table.h` 的 8 MiB 上限、UTF-8 校验与安全解析机制。
- **合并规则（字段级覆盖）**：
  1. 先加载 `data/song_metadata.toml` 到 `std::map<int, SongMetadata>`。
  2. 再加载根目录 `song_metadata.toml`：
     - 同一 PVID 下，用户填写的非空字段覆盖内置对应字段（如只填 `bpm = "180"` 时，保留内置的 `release_date`）；
     - 内置表中没有的 PVID（如自制谱）直接新增条目；
     - 若用户同时写了 `bpm = "160"` 与某个分难度字段（如 `bpm_ex_extreme = "180"`），`bpm` 作为默认基线，分难度字段覆盖对应难度。
  3. 语法错误或非法字段只记录到 `Catalog::diagnostics`，不覆盖、不损坏用户文件。

### 3.3 C++ 数据结构（`src/core.h`）

```cpp
struct BpmValue {
    std::string text;       // 原始展示文本，如 "175"、"169.37"、"133~267"
    float minBpm = 0.0f;    // 区间下限（单值时等于 maxBpm）
    float maxBpm = 0.0f;    // 区间上限（排序主键）
    bool available = false; // 是否有有效数值
};

struct SongMetadata {
    int releaseDate = 0;        // YYYYMMDD，0 表示无日期
    int exexReleaseDate = 0;    // YYYYMMDD，0 表示无 ExEx 日期
    std::array<BpmValue, 5> bpm{}; // Easy / Normal / Hard / Extreme / ExExtreme
    std::string note;           // 变速/额外说明
    bool bpmVaries = false;     // 有效难度间是否存在不同 BPM
};
```

挂入 `diva::Song`：`SongMetadata metadata;`。

---

## 4. UI 布局、格式化与 Tooltip 规范

### 4.1 歌曲表 9 列布局

列顺序：`曲名 / 别名 · 来源` | `发布日期` | `BPM` | `EASY` | `NORMAL` | `HARD` | `EXTREME` | `EX EXT` | `PVID`

| 列索引 | 列名（zh-CN / en / ja） | 宽度策略（19px 基准 `unit`） | 对齐方式 |
| --- | --- | --- | --- |
| 0 | `曲名 / 别名 · 来源` / `Title / Alias · Source` / `曲名 / 別名 · ソース` | `WidthStretch` | 左对齐（保留 `nameInset`） |
| 1 | `发布日期` / `Release Date` / `公開日` | `WidthFixed`，`~98 * unit`（适配 10 字符日期 + 排序箭头） | 居中 |
| 2 | `BPM` / `BPM` / `BPM` | `WidthFixed`，`~82 * unit`（适配 `133~267` + 排序箭头） | 居中 |
| 3–7 | `EASY` / `NORMAL` / `HARD` / `EXTREME` / `EX EXT` | `WidthFixed`，`chip.x`（`68 * unit`，不变） | 居中 |
| 8 | `PVID` | `WidthFixed`，`pvidWidth`（不变） | 居中 |

- **表头字体处理**：当前 `headerFont` 仅加载了基本拉丁字符，导致中文 `发布日期` 和日文 `公開日` 无法用 `headerFont` 渲染。改造方案：非 ASCII 表头（第 0、1 列）使用主字体按表头字号（或 `ImGui::GetFont()`）绘制，或在构建 `headerFont` 时把当前语言的表头字符串加入 `ImFontGlyphRangesBuilder`，确保三语清晰锐利、无缺字。
- **表头高度与风格**：保持现有紧凑 `headerHeight = 40 * unit`，与当前珍珠白 / 深色两套主题完全一致。

### 4.2 发布日期三语纯数字规范

统一纯数字、固定 10 字符等宽，不带“年/月/日”文字：

- `zh-CN`：`YYYY-MM-DD`（例：`2010-01-08`）
- `ja`：`YYYY/MM/DD`（例：`2010/01/08`）
- `en`：`MM/DD/YYYY`（例：`01/08/2010`）
- 无数据时显示 `—`（使用与无谱面一致的次级淡色 `Palette().songMetaText` 降透明度）。

### 4.3 BPM 列展示规则

- **当前生效 BPM 解析函数 `ResolveSongBpm(const Song& song, int filterDifficulty)`**：
  - 若顶部「含有难度」筛选了具体难度 `d`（`0..4`）：直接取 `song.metadata.bpm[d]`。
  - 若「含有难度」为「全部难度」（`-1`）：按优先级 `Extreme(3) → Hard(2) → Normal(1) → Easy(0) → ExExtreme(4)` 取首个 `available` 的条目。
- **展示文本**：显示 `entry.text`（如 `175`、`169.37`、`133~267`）；若 `bpmVaries` 为真，文本末尾可附极轻的 `*` 标记（或保持纯数字、靠悬停 Tooltip 展开），避免窄列溢出；无数据时显示 `—`。

### 4.4 Tooltip 规范

- **「发布日期」表头 Tooltip**：
  - 提示点击可切换升序 / 降序 / 默认排序；
  - 明确告知数据来源为内置转换的官谱元信息表（`data/song_metadata.toml`），如需修改或为自制谱补充，请编辑 Mod 根目录的 `song_metadata.toml`（版本更新不会覆盖）。
- **「BPM」表头 Tooltip**：
  - 同上，提示点击切换排序 + 数据来源于内置转换表 + 自定义修改路径 `song_metadata.toml`。
- **「发布日期」单元格 Tooltip**：
  - 若存在 `exexReleaseDate`，悬停展示主曲公开日期与 `ExExtreme` 公开日期（均按当前语言数字格式）。
- **「BPM」单元格 Tooltip**：
  - 当该曲有任意 BPM 数据且（各难度存在差异或存在 `note` 额外说明）时，悬停展示 5 个难度的完整 BPM 明细与 `note`。

### 4.5 工具栏精简（移除顶部「排序：」下拉框）

- 移除原 `src/ui.cpp` 中的 `ControlGroupLabel(Tr(Tx::sort_label))` 和 `ImGui::Combo("##结果排序", ...)`。
- `刷新曲库`、`重载样式` 按钮保留并紧凑排布（可放在筛选行右侧，空间不足时自动换行），列表可用纵向高度进一步增加。

---

## 5. 全表头三态排序协议

### 5.1 排序状态定义（`src/core.h`）

```cpp
enum class SongSortColumn {
    Default = 0,
    Name,
    ReleaseDate,
    Bpm,
    Easy,
    Normal,
    Hard,
    Extreme,
    ExExtreme,
    Pvid,
};

enum class SortDirection {
    None = 0,
    Ascending,
    Descending,
};
```

在 `diva::Query` 中替换原 `int sort = 0;` 为：
```cpp
SongSortColumn sortColumn = SongSortColumn::Default;
SortDirection sortDirection = SortDirection::None;
```

### 5.2 点击状态机

- 点击列 `C`：
  - 若 `sortColumn != C`：`sortColumn = C; sortDirection = SortDirection::Ascending;`
  - 若 `sortColumn == C` 且 `sortDirection == Ascending`：`sortDirection = SortDirection::Descending;`
  - 若 `sortColumn == C` 且 `sortDirection == Descending`：`sortColumn = SongSortColumn::Default; sortDirection = SortDirection::None;`
- 视觉反馈：
  - 激活排序列在表头文字右侧显示 ` ↑`（升序）或 ` ↓`（降序）（主字体图集已包含 `↑↓`），文字颜色切换为主题强调色/高对比标题色，鼠标悬停表头有轻微底色高亮，明确可点击感。

### 5.3 排序比较与「缺失值一律沉底」规则

所有排序均使用 `std::stable_sort`，最终平局兜底统一为 `x.id < y.id`：

| `sortColumn` | 缺失判定（升/降序一律排最后） | 主比较键 | 平局次键 |
| --- | --- | --- | --- |
| `Default` | 无 | 有搜索词：`score` 降序；无搜索词：`id` 升序 | `id` 升序 |
| `Name` | 无 | 英文界面优先 `englishKey`，否则 `nameKey` | `id` 升序 |
| `ReleaseDate` | `releaseDate == 0` | `releaseDate`（`YYYYMMDD`） | `id` 升序 |
| `Bpm` | `!ResolveSongBpm(s, difficulty).available` | `maxBpm`（区间上限，如 `133~267` 取 `267`） | `minBpm`（同方向）→ `id` 升序 |
| `Easy`–`ExExtreme` | `!s.charts[style][d].available` | `s.charts[style][d].level` | `id` 升序 |
| `Pvid` | 无 | `s.id` | — |

---

## 6. 运行态记忆（`ui_state.ini`）

### 6.1 文件格式

存放于 Mod 根目录 `ui_state.ini`（UTF-8，不打入发行包）：

```ini
# 由 DIVA 游戏内搜索自动维护的界面状态记忆，无需手动编辑。
song_sort_column=default
song_sort_direction=none
song_filter_pack=
song_filter_difficulty=-1
```

### 6.2 读写生命周期

- **启动加载**：与 `ReloadStyle()` / `LoadFavorites()` 同阶段调用 `LoadUiState()`，解析字段并做合法性校验（非法枚举或越界难度静默回退默认值）。
- **曲包有效性兜底**：`Catalog` 首次就绪后，若记忆的 `song_filter_pack` 非空且在当前已启用曲包列表中不存在，自动回退为空（全部来源），防止玩家卸载某曲包后下次打开看到空列表。
- **风格字段**：`query.style` 不写入 `ui_state.ini`，保持每次打开面板时由 `onOpen` 自动同步游戏当前风格（ARCADE / CONSOLE / MIXED）。
- **后台原子保存**：排序、曲包或难度任一变化时，触发后台 `searchExecutor` 写入 `ui_state.ini.tmp` 后原子替换 `ui_state.ini`（复用 `WriteSettingValue` / `SaveFavorites` 风格，绝不在渲染帧阻塞磁盘 IO）。

---

## 7. 多语言（`locales/{zh-CN,en,ja}.toml`）

所有玩家可见文案均通过 `locales/*.toml` 生成，不在 C++ 中硬编码：

- 表头列名：`song.column_release_date`（`发布日期` / `Release Date` / `公開日`）、`song.column_bpm`（`BPM`）
- 表头 Tooltip：`song.tooltip_header_release_date`、`song.tooltip_header_bpm`（均含排序提示与 `data/song_metadata.toml` → `song_metadata.toml` 编辑指引）
- 单元格 Tooltip：`song.tooltip_release_date`、`song.tooltip_exex_release_date`、`song.tooltip_bpm_header`、`song.tooltip_bpm_note`
- 用户覆盖模板头注释：`song_metadata.user_header`

---

## 8. 实施与验收计划

1. **数据管线**：编写 `scripts/convert_song_metadata.py` 并生成 `data/song_metadata.toml`，校验 256 首覆盖率、日期与 BPM 解析无遗漏。
2. **核心层**：新增 `src/song_metadata.h/.cpp`（加载内置表 + 生成/合并用户覆盖表）、更新 `src/core.h/.cpp`（`SongMetadata`、`SongSortColumn`、`SortDirection`、全列排序与缺失值沉底）与 `src/ui_state.h/.cpp`（`ui_state.ini` 读写）。
3. **设置防覆盖**：更新 `ReloadStyle()` 支持首次从 `settings.default.ini`/默认值生成 `settings.ini`，并新增 `settings.default.ini`。
4. **界面层**：更新 `src/ui.h/.cpp`（9 列布局、日期格式化、BPM 解析、表头三态点击与排序箭头、表头与单元格 Tooltip、移除顶部排序下拉框）、更新 `locales/{zh-CN,en,ja}.toml`。
5. **版本与打包脚本**：将 `CMakeLists.txt`、`config/config.toml`、`src/mod.cpp`、`scripts/package.ps1`、`scripts/update-deployment.ps1`、`scripts/deploy.ps1` 同步更新至 `1.3.6`。
6. **自动测试与离线预览**：
   - 补充 `SearchTests`（元信息加载与用户覆盖、各列升降序与缺失值沉底、变速区间排序、三语日期格式化、状态记忆读写）与 `ViewCheck`（表头点击三态循环、移除排序下拉框回归）；
   - 运行 `scripts/build.ps1`、`ctest`（含 `I18nCheck`、`check-i18n.ps1`）；
   - 运行 `SearchPreview.exe` 生成 Pearl / Classic 主题与 `zh-CN` / `en` / `ja` 三语截图并目视检查列宽、对齐与字形；
   - 运行 `scripts/package.ps1` 验证 ZIP 内容白名单。
7. **部署检查**：实时检测 `DivaMegaMix.exe` 是否运行，未运行则执行更新部署。