#include "core.h"
#include "user_song_aliases.h"
#include "song_metadata.h"
#include "dsc_bpm.h"
#include <tuple>
#include "i18n.h"
#include <toml.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <regex>
#include <sstream>

namespace diva {
// 清除行首尾空白和 UTF-8 BOM；参数 value 为原始文本。
static std::string Trim(std::string value) {
    if(value.starts_with("\xEF\xBB\xBF")) value.erase(0,3);
    auto a=value.find_first_not_of(" \t\r\n"),b=value.find_last_not_of(" \t\r\n");
    return a==std::string::npos?"":value.substr(a,b-a+1);
}
// 读取 PV 属性且保留字段来源；参数 path/source 为文件与来源名称。
Fields ReadPvdb(const fs::path& path,const std::string& source) {
    std::ifstream in(path,std::ios::binary); std::string line; Fields out;
    static const std::regex pattern(R"(^pv_([0-9]+)\.(.+?)=(.*)$)");
    while(std::getline(in,line)) {
        line=Trim(line); if(line.empty() || line[0]=='#') continue;
        std::smatch match; if(!std::regex_match(line,match,pattern)) continue;
        try { int id=std::stoi(match[1]); if(id>0 && id<10000000) out[id][match[2]]={Trim(match[3]),source}; } catch(...) {}
    } return out;
}
// 解析游戏星级常量；参数 text 为等级表示。
float ParseLevel(const std::string& text) {
    try { if(text.starts_with("PV_LV_")) { auto s=text.substr(6); std::replace(s.begin(),s.end(),'_','.'); return std::stof(s); } return std::stof(text); } catch(...) { return 0; }
}
struct Root { fs::path path; std::string name; };
// 记录影响已加载曲库的文件版本；参数 path/key 为路径与累计指纹。
static void Fingerprint(const fs::path& path,std::string& key) {
    std::error_code error;
    if(fs::is_regular_file(path,error)) key+=Utf8(path.wstring())+":"+std::to_string(fs::file_size(path,error))+":"+std::to_string(fs::last_write_time(path,error).time_since_epoch().count())+"\n";
}
// 按照低到高优先级覆盖单个属性；参数 dest/source 为累计与新属性。
static void Overlay(Fields& dest,const Fields& source) {
    for(const auto& [id,fields]:source) for(const auto& [key,value]:fields) dest[id][key]=value;
}
// 读取有默认值的配置；参数 path 为配置文件，诊断写入 diagnostics。
static toml::table Config(const fs::path& path,std::vector<std::string>& diagnostics) {
    if(!fs::exists(path)) return {};
    try { std::ifstream in(path,std::ios::binary); return toml::parse(in,Utf8(path.wstring())); }
    catch(...) { diagnostics.push_back("配置解析失败："+Utf8(path.wstring())); return {}; }
}
struct ResolvedScript {
    bool available = false;
    std::string source;
    fs::path physicalFile;
};
// 查找实际脚本覆盖；参数 script 为逻辑路径、roots 为高优先级在前的目录、fallback 为原来源。
static ResolvedScript Resolve(const std::string& script,const std::vector<Root>& roots,const std::string& fallback,const std::map<std::string,std::string>& officialScripts) {
    if(script.empty()) return {false,fallback,{}};
    auto p=fs::path(Wide(script));
    if(p.is_absolute() || script.find("..")!=std::string::npos) return {false,fallback,{}};
    for(const auto& root:roots) {
        const auto candidate=root.path/p;
        if(fs::is_regular_file(candidate)) return {true,root.name,candidate};
    }
    // 随发行包的官方元数据对应 CPK 内脚本，不依赖开发机解包路径。
    if(const auto official=officialScripts.find(script);official!=officialScripts.end()) return {true,official->second,{}};
    return {false,fallback,{}};
}
// 生成配置对应的曲库快照；参数 home/game 为本 Mod 和游戏目录。
Catalog LoadCatalog(const fs::path& home,const fs::path& game) {
    auto start=std::chrono::steady_clock::now(); Catalog out; Fields fields;
    Overlay(fields,ReadPvdb(home/"data/base_pv_db.txt",Tr(Tx::source_base_game)));
    if(fs::exists(game/"diva_dlc00.cpk")) Overlay(fields,ReadPvdb(home/"data/dlc_pv_db.txt",Tr(Tx::source_official_dlc)));
    // 官方脚本身份与后续PVDB字段来源分开：Mod复制同一路径并不会让CPK内原版谱面消失。
    std::map<std::string,std::string> officialScripts;
    for(const auto& [id,attributes]:fields) {
        (void)id;
        for(const auto& [key,value]:attributes) if(key.ends_with(".script_file_name") && !value.first.empty()) officialScripts.emplace(value.first,value.second);
    }
    std::map<int,std::set<std::string>> associations;
    std::map<int,std::set<std::string>> translatedNames;
    std::vector<Root> roots;
    bool ncEnabled=false;
    Fingerprint(game/"config.toml",out.configurationKey);
    auto dml=Config(game/"config.toml",out.diagnostics);
    auto mods=game/fs::path(Wide(dml["mods"].value_or<std::string>("mods")));
    std::vector<fs::path> paths;
    if(dml["enabled"].value_or(true) && fs::is_directory(mods)) {
        if(auto a=dml["priority"].as_array(); a && !a->empty()) {
            for(auto& value:*a) { auto name=value.value_or<std::string>(""); if(!name.empty()) paths.push_back(mods/fs::path(Wide(name))); }
        } else {
            for(auto& entry:fs::directory_iterator(mods)) if(entry.is_directory()) paths.push_back(entry.path());
            std::sort(paths.begin(),paths.end());
        }
    }
    for(const auto& path:paths) {
        if(!fs::is_regular_file(path/"config.toml")) continue;
        Fingerprint(path/"config.toml",out.configurationKey);
        auto cfg=Config(path/"config.toml",out.diagnostics);
        if(!cfg["enabled"].value_or(true)) continue;
        if(auto dlls=cfg["dll"].as_array()) for(auto& dll:*dlls) if(Normalize(dll.value_or<std::string>(""))=="newclassics.dll") ncEnabled=true;
        auto name=cfg["name"].value_or(Utf8(path.filename().wstring()));
        // 歌词包的可选歌名表 use_song_name 只作检索别名，不参与游戏 PVDB 覆盖；按目录识别，不依赖包名。
        if(fs::is_directory(path/"use_song_name")) {
            for(const auto& region:{"rom_steam_cn","rom_steam_tw"}) for(const auto& file:{"pv_db.txt","mdata_pv_db.txt","mod_pv_db.txt","mod_nc_pv_db.txt"}) {
                auto translated=path/"use_song_name"/region/"rom"/file;
                Fingerprint(translated,out.configurationKey);
                for(const auto& [id,attrs]:ReadPvdb(translated,name)) {
                    auto entry=attrs.find("song_name");
                    if(entry!=attrs.end() && !entry->second.first.empty()) translatedNames[id].insert(entry->second.first);
                }
            }
        }
        if(auto includes=cfg["include"].as_array()) for(auto& item:*includes) {
            auto relative=item.value_or<std::string>(""); if(relative.empty()) continue;
            auto root=path/fs::path(Wide(relative)); if(fs::is_directory(root)) roots.push_back({root,name});
        }
    }
    // DML 第一个目录优先；先加载低优先级，再逐字段覆盖。
    for(auto root=roots.rbegin();root!=roots.rend();++root) {
        for(const auto& rom:{"rom","rom_steam","rom_steam_en","rom_steam_cn"}) {
            for(const auto& file:{"mdata_pv_db.txt","mod_pv_db.txt"}) {
                auto path=root->path/rom/file;Fingerprint(path,out.configurationKey);
                auto parsed=ReadPvdb(path,root->name);
                for(const auto& [id,f]:parsed) { (void)f; associations[id].insert(root->name); }
                Overlay(fields,parsed);
            }
        }
    }
    // New Classics 在常规 PVDB 之后按相同优先级追加 mdata_nc_pv_db.txt 与 mod_nc_pv_db.txt。
    if(ncEnabled) {
        for(auto root=roots.rbegin();root!=roots.rend();++root) {
            for(const auto& rom:{"rom","rom_steam","rom_steam_en","rom_steam_cn"}) {
                for(const auto& file:{"mdata_nc_pv_db.txt","mod_nc_pv_db.txt"}) {
                    auto path=root->path/rom/file;Fingerprint(path,out.configurationKey);
                    auto parsed=ReadPvdb(path,root->name);
                    for(const auto& [id,f]:parsed) { (void)f; associations[id].insert(root->name); }
                    Overlay(fields,parsed);
                }
            }
        }
    }
    std::map<int,Song> songs;
    std::map<std::tuple<int,int,int>,fs::path> chartFiles;
    const std::array<std::string,4> names={"easy","normal","hard","extreme"};
    for(const auto& [id,attrs]:fields) {
        auto& song=songs[id]; song.id=id;
        // 按属性名称取值；参数 key 为属性路径。
        auto get=[&](const std::string& key)->std::string { auto it=attrs.find(key); return it==attrs.end()?"":it->second.first; };
        song.name=get("song_name"); song.english=get("song_name_en"); song.reading=get("song_name_reading");
        song.hidden=get("hidden")=="1";
        if(song.name.empty()) song.name=song.english.empty()?"PV "+std::to_string(id):song.english;
        if(auto it=attrs.find("song_name");it!=attrs.end()) song.source=it->second.second;
        for(int d=0;d<4;++d) {
            auto prefix="difficulty."+names[d]+".";
            int length=0;
            try { auto raw=get(prefix+"length"); if(!raw.empty()) length=std::clamp(std::stoi(raw),0,16); } catch(...) {}
            for(int index=0;index<length;++index) {
                auto p=prefix+std::to_string(index)+".";
                auto scriptKey=p+"script_file_name"; auto it=attrs.find(scriptKey);
                if(it==attrs.end()) continue;
                int actual=(d==3 && (index>0 || get(p+"attribute.extra")=="1"))?4:d;
                auto resolved=Resolve(it->second.first,roots,it->second.second,officialScripts);
                song.charts[0][actual]={ParseLevel(get(p+"level")),it->second.first,resolved.source,resolved.available,{}};
                if(!resolved.physicalFile.empty()) chartFiles[{id,0,actual}]=resolved.physicalFile;
            }
        }
        // 仅修改歌名/歌词的汉化或别名补丁不提供谱面文件，不应覆盖原曲包来源（如“官方基础包”/“官方 DLC”）。
        bool sourceProvidesChart=false;
        std::string chartSource;
        for(const auto& chart:song.charts[0]) {
            if(!chart.available || chart.source.empty()) continue;
            if(chartSource.empty()) chartSource=chart.source;
            if(chart.source==song.source) { sourceProvidesChart=true; break; }
        }
        if(!sourceProvidesChart && !chartSource.empty()) song.source=chartSource;
        if(!song.source.empty()) associations[id].insert(song.source);
    }
    // NC 对同一歌曲和难度的列表以高优先级为准；无 script 条目继承官方谱面。
    struct NcEntry { toml::table table; std::string source; };
    std::map<std::pair<int,int>,NcEntry> nc;
    const std::array<std::string,5> ncNames={"easy","normal","hard","extreme","ex_extreme"};
    for(auto root=roots.rbegin();root!=roots.rend();++root) {
        auto path=root->path/"rom/nc_db.toml";
        if(!ncEnabled || !fs::exists(path)) continue;
        Fingerprint(path,out.configurationKey);
        auto db=Config(path,out.diagnostics);
        if(auto list=db["songs"].as_array()) for(auto& item:*list) {
            auto table=item.as_table(); if(!table) continue;
            int id=(int)(*table)["id"].value_or<int64_t>(0); if(!songs.contains(id)) continue;
            for(int d=0;d<5;++d) if((*table)[ncNames[d]].is_array()) nc.insert_or_assign({id,d},NcEntry{*table,root->name});
            associations[id].insert(root->name);
        }
    }
    for(auto& [key,entry]:nc) {
        auto [id,d]=key; auto& song=songs[id]; auto inherited=song.charts[0][d];
        fs::path inheritedFile;
        if(auto fIt=chartFiles.find({id,0,d});fIt!=chartFiles.end()) inheritedFile=fIt->second;
        for(int s=0;s<3;++s) { song.charts[s][d]={}; chartFiles.erase({id,s,d}); }
        auto list=entry.table[ncNames[d]].as_array();
        for(auto& node:*list) {
            auto t=node.as_table(); if(!t) continue;
            auto style=(*t)["style"].value_or<std::string>("ARCADE");
            int s=style=="CONSOLE"?1:style=="MIXED"?2:style=="ARCADE"?0:-1;
            if(s<0) continue;
            auto script=(*t)["script_file_name"].value_or<std::string>("");
            if(script.empty()) {
                song.charts[s][d]=inherited;
                if(!inheritedFile.empty()) chartFiles[{id,s,d}]=inheritedFile;
            } else {
                auto resolved=Resolve(script,roots,entry.source,officialScripts);
                auto level=(*t)["level"].value_or<std::string>("");
                song.charts[s][d]={ParseLevel(level),script,resolved.source,resolved.available,{}};
                if(!resolved.physicalFile.empty()) chartFiles[{id,s,d}]=resolved.physicalFile;
            }
        }
    }
    ApplyUserSongAliases(songs,translatedNames,home,out);
    ApplySongMetadata(songs,home,out);
    ApplyDscBpmAutoExtraction(songs,chartFiles,home,out);
    std::set<std::string> packs;
    for(auto& [id,song]:songs) {
        for(const auto& translated:translatedNames[id]) {
            if(!song.aliases.empty()) song.aliases+='|';
            song.aliases+=translated;
        }
        song.sources.assign(associations[id].begin(),associations[id].end());
        for(auto& style:song.charts) for(auto& c:style) if(c.available) {
            if(std::find(song.sources.begin(),song.sources.end(),c.source)==song.sources.end()) song.sources.push_back(c.source);
        }
        for(const auto& p:song.sources) packs.insert(p);
        PrepareSong(song); out.songs.push_back(std::move(song));
    }
    out.packs.assign(packs.begin(),packs.end());
    CountPackSongs(out);
    if(out.songs.empty()) out.diagnostics.push_back("未读取到歌曲，请检查发行包 data 目录。");
    out.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    return out;
}
}
