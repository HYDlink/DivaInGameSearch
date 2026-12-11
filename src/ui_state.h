#pragma once
#include "core.h"
#include <filesystem>
#include <string>
#include <string_view>

namespace diva {
// 持久化保存的界面运行态（与玩家手改的 settings.ini 分离，升级不会被发行包覆盖）。
struct UiState {
    SongSortColumn songSortColumn = SongSortColumn::Default;
    SortDirection songSortDirection = SortDirection::None;
    std::string songFilterPack;
    int songFilterDifficulty = -1;
};

// 参数 col 为歌曲排序列枚举；返回写入 ui_state.ini 的稳定键名。
const char* SongSortColumnName(SongSortColumn col);
// 参数 text 为配置文件中的排序列名；未知值返回 SongSortColumn::Default。
SongSortColumn ParseSongSortColumn(std::string_view text);
// 参数 dir 为排序方向枚举；返回写入 ui_state.ini 的稳定键名。
const char* SortDirectionName(SortDirection dir);
// 参数 text 为配置文件中的排序方向；未知值返回 SortDirection::None。
SortDirection ParseSortDirection(std::string_view text);
// 参数 path 为 ui_state.ini 路径；读取并返回合法化后的界面状态。
UiState LoadUiState(const std::filesystem::path& path);
// 参数 path/state 为目标文件与状态；通过临时文件原子替换保存。
bool SaveUiState(const std::filesystem::path& path, const UiState& state);
}
