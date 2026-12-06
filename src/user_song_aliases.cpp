#include "user_song_aliases.h"
#include "i18n.h"
#include "user_table.h"
#include <toml.hpp>

namespace diva {
namespace {
constexpr const char* kUserFile="song_aliases.toml";
constexpr const char* kReferenceFile="song_aliases_reference.toml";
constexpr int kMaxSongPvid=9999999;

// 参数 songs/translatedNames 为当前曲库与已解析的中文Mod译名；生成空白别名行及PVID、原名等参照注释。
std::string ReferenceRows(const std::map<int,Song>& songs,const std::map<int,std::set<std::string>>& translatedNames) {
    std::string rows="[song]\n";
    for(const auto& [id,song]:songs) {
        std::string translated;
        if(const auto it=translatedNames.find(id);it!=translatedNames.end()) {
            for(const auto& name:it->second) {
                if(!translated.empty()) translated+=" / ";
                translated+=name;
            }
        }
        rows+=std::to_string(id)+" = \"\" # "+SanitizeTableComment(song.name)+" | "+
            SanitizeTableComment(song.english)+" | "+SanitizeTableComment(translated)+" | "+
            SanitizeTableComment(song.source)+"\n";
        if(rows.size()>kUserTableMaxBytes) return {};
    }
    return rows=="[song]\n"?std::string{}:rows;
}
}

void ApplyUserSongAliases(std::map<int,Song>& songs,const std::map<int,std::set<std::string>>& translatedNames,
    const std::filesystem::path& home,Catalog& out) {
    SyncUserTableFiles(home,kUserFile,kReferenceFile,
        Tr(Tx::song_aliases_user_header),Tr(Tx::song_aliases_reference_header),
        ReferenceRows(songs,translatedNames),out.diagnostics,"曲目别名表");
    const auto path=home/kUserFile;
    std::error_code error;
    if(!fs::exists(path,error)) return;
    const auto text=ReadUserTableText(path);
    if(!text) {out.diagnostics.push_back("自定义曲目别名表无法读取或超过8MiB；忽略用户曲目别名。");return;}
    if(!ValidateUserTableUtf8(*text)) {out.diagnostics.push_back("自定义曲目别名表不是有效UTF-8；忽略用户曲目别名。");return;}
    toml::table config;
    try {config=toml::parse(*text);}
    catch(const std::exception&) {out.diagnostics.push_back("自定义曲目别名表TOML语法错误；忽略用户曲目别名，未改写用户文件。");return;}
    const auto table=config["song"].as_table();
    if(!table) {out.diagnostics.push_back("自定义曲目别名表缺少[song]分组；忽略用户曲目别名。");return;}
    size_t applied=0,invalid=0,unknown=0;
    for(const auto& [number,value]:*table) {
        const auto id=ParseUserTableId(number.str(),kMaxSongPvid);
        const auto alias=value.value<std::string>();
        if(!id || !alias) {++invalid;continue;}
        if(alias->empty() || alias->find_first_not_of(' ')==std::string::npos) continue;
        if(!ValidUserTableValue(*alias)) {++invalid;continue;}
        const auto found=songs.find(*id);
        if(found==songs.end()) {++unknown;continue;}
        found->second.aliases=*alias;
        ++applied;
    }
    out.diagnostics.push_back("用户曲目别名：采用 "+std::to_string(applied)+" 首，无效行 "+std::to_string(invalid)+
        " 行，未知编号 "+std::to_string(unknown)+" 个；与中文Mod译名共存。");
}
}
