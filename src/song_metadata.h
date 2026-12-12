#pragma once
#include "core.h"
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace diva {
// 参数 text 为日期文本（支持 YYYY-MM-DD / YYYY/MM/DD / YYYY.MM.DD）；返回 YYYYMMDD 整数，无效返回 0。
int ParseReleaseDate(std::string_view text);
// 参数 yyyymmdd 为日期整数，locale 为界面语言代码（zh-CN / ja / en）；返回对应地区纯数字日期，无效返回空串。
std::string FormatReleaseDate(int yyyymmdd, std::string_view locale);
// 参数 text 为 BPM 文本（支持单值、小数及 min~max 区间）；解析展示文本与排序上下限。
BpmValue ParseBpmValue(std::string_view text);
// 参数 song/style/difficulty 为歌曲、风格与难度；按“用户覆盖 > 街机内置表 > 谱面 .dsc 提取 > 内置兜底”返回该谱面 BPM。
const BpmValue& ResolveChartBpm(const Song& song, int style, int difficulty);
// 参数 song/style/filterDifficulty/preferredDifficulty 为歌曲、风格、筛选难度（-1 表示全部）与当前选中难度；返回展示与排序用 BPM。
const BpmValue& ResolveSongBpm(const Song& song, int style, int filterDifficulty, int preferredDifficulty = -1);
// 参数 song/filterDifficulty 为歌曲与当前筛选难度（-1 表示全部难度）；街机风格兼容重载。
const BpmValue& ResolveSongBpm(const Song& song, int filterDifficulty);
// 参数 song/style 为歌曲与当前风格；判断该曲在当前风格下各可用难度是否存在不同的 BPM。
bool SongBpmVaries(const Song& song, int style);
// 参数 songs/home/out 为曲目映射、插件目录与目录快照；
// 加载内置 data/song_metadata.toml，首次生成根目录用户覆盖模板 song_metadata.toml，并按字段级合并用户覆盖。
void ApplySongMetadata(std::map<int, Song>& songs, const std::filesystem::path& home, Catalog& out);
}
