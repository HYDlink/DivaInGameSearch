#include "customization_names.h"
#include "user_table.h"
#include <toml.hpp>

namespace diva {
namespace {
// 用户名称文件只处理模型稳定ID，不与发型、饰品共用编号。
constexpr const char* kUserFile="module_names.toml";
constexpr const char* kReferenceFile="module_names_reference.toml";
constexpr const char* kUserSource="user:module-names";
constexpr int kMaxModuleId=100000;

// 参数 item/out 为最终物品定义与目录；返回便于用户辨认的来源显示名。
std::string DefinitionLabel(const CustomizationItem& item,const CustomizationCatalog& out) {
    if(item.definitionSource.starts_with("official:")) return Tr(Tx::source_official);
    for(const auto& source:out.sources) if(source.id==item.definitionSource) return source.name;
    return item.definitionSource;
}

// 参数 items/out 为尚未应用用户显示名的有效实体与目录；生成空白名称行及稳定ID、原名等参照注释。
std::string ReferenceRows(const CustomizationItemMap& items,const CustomizationCatalog& out) {
    std::string rows="[module]\n";
    for(const auto& [key,item]:items) if(key.kind==CustomizationKind::Module) {
        const auto original=item.rawFields.find("name");
        rows+=std::to_string(key.id)+" = \"\" # "+SanitizeTableComment(item.name)+" | "+
            SanitizeTableComment(original==item.rawFields.end()?std::string{}:original->second)+" | "+
            SanitizeTableComment(CustomizationCharacterName(item.character))+" | "+SanitizeTableComment(DefinitionLabel(item,out))+" | "+
            SanitizeTableComment(item.cos)+"\n";
        if(rows.size()>kUserTableMaxBytes) return {};
    }
    return rows=="[module]\n"?std::string{}:rows;
}
}

// 参数 items/home/out 为有效实体、插件目录与目录诊断；用户显示名拥有最高优先级，原显示名保留为检索别名。
void ApplyUserModuleNames(CustomizationItemMap& items,const fs::path& home,CustomizationCatalog& out) {
    SyncUserTableFiles(home,kUserFile,kReferenceFile,
        Tr(Tx::module_names_user_header),Tr(Tx::module_names_reference_header),
        ReferenceRows(items,out),out.diagnostics,"服装名称表");
    const auto path=home/kUserFile;
    std::error_code error;if(!fs::exists(path,error)) return;
    const auto text=ReadUserTableText(path);
    if(!text) {out.diagnostics.push_back("自定义服装名称表无法读取或超过8MiB；使用原有名称。");return;}
    if(!ValidateUserTableUtf8(*text)) {out.diagnostics.push_back("自定义服装名称表不是有效UTF-8；使用原有名称。");return;}
    toml::table config;
    try {config=toml::parse(*text);}
    catch(const std::exception&) {out.diagnostics.push_back("自定义服装名称表TOML语法错误；使用原有名称，未改写用户文件。");return;}
    const auto modules=config["module"].as_table();
    if(!modules) {out.diagnostics.push_back("自定义服装名称表缺少[module]分组；使用原有名称。");return;}
    size_t applied=0,invalid=0,unknown=0;
    for(const auto& [number,value]:*modules) {
        const auto id=ParseUserTableId(number.str(),kMaxModuleId);const auto name=value.value<std::string>();
        if(!id || !name) {++invalid;continue;}
        if(name->empty() || name->find_first_not_of(' ')==std::string::npos) continue;
        if(!ValidUserTableValue(*name)) {++invalid;continue;}
        const auto found=items.find({CustomizationKind::Module,*id});
        if(found==items.end()) {++unknown;continue;}
        auto& item=found->second;item.aliases.push_back(item.name);item.name=*name;item.nameSource=kUserSource;
        for(auto& contribution:item.sources) if(contribution.role==CustomizationContributionRole::Name) contribution.effective=false;
        item.sources.push_back({kUserSource,CustomizationContributionRole::Name,true});++applied;
    }
    if(applied) out.sources.push_back({kUserSource,Tr(Tx::module_names_source),"","",false});
    // 用户名称不参与实体指纹，改名刷新不应被误判为游戏资源变更；目录代数仍会使旧查询失效。
    out.diagnostics.push_back("用户服装名称：采用 "+std::to_string(applied)+" 件，无效行 "+std::to_string(invalid)+
        " 行，未知编号 "+std::to_string(unknown)+" 个；仅影响搜索面板。");
}
}
