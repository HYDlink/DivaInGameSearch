#pragma once
#include "core.h"
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace diva {
// 参数 songs/translatedNames/home/out 为当前有效曲目映射、中文Mod译名表、插件目录与目录快照；
// 同步生成曲目别名用户模板（仅首次）与自动参照表（每次更新），并将用户别名附加到对应曲目。
void ApplyUserSongAliases(std::map<int,Song>& songs,const std::map<int,std::set<std::string>>& translatedNames,
    const std::filesystem::path& home,Catalog& out);
}
