#include "customization_ui.h"
#include "search_ui_style.h"
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace diva {
namespace {
constexpr float kPreviewHeight=280.0f;
constexpr float kCardHeight=340.0f;
constexpr float kGridGap=12.0f;
constexpr float kMinimumCardWidth=204.0f;
constexpr float kWideAspectThreshold=1.35f;
constexpr auto kHoverDelay=std::chrono::milliseconds(350);

// 参数 view 为当前服装搜索界面；列表或条件变化时清理旧悬浮身份。
void ClearHoveredItem(CustomizationView& view) {
    view.hoveredKey.reset();
    view.hoverSince={};
}

// 参数 catalog/id 为当前目录和来源稳定ID，返回包含来源身份的完整显示名。
std::string SourceLabel(const CustomizationCatalog& catalog,const std::string& id) {
    auto source=std::find_if(catalog.sources.begin(),catalog.sources.end(),[&](const auto& value){return value.id==id;});
    if(source==catalog.sources.end()) return id;
    const auto location=source->modDirectory.empty()?source->id:source->modDirectory+"/"+source->includeRoot;
    return source->name+" ["+location+"]"+((source->currentMod || source->id.starts_with("official:"))?"":Tr(Tx::source_imported));
}

// 参数 catalog/id/counts 为目录、来源稳定ID和关联数量快照，返回下拉框短标签。
std::string SourceFilterLabel(const CustomizationCatalog& catalog,const std::string& id,const std::map<std::string,size_t>& counts) {
    auto source=std::find_if(catalog.sources.begin(),catalog.sources.end(),[&](const auto& value){return value.id==id;});
    if(source==catalog.sources.end()) return id;
    auto count=counts.find(id);
    const size_t associated=count==counts.end()?0:count->second;
    return Trf(Tx::filter_linked,{{"name",source->name},{"count",std::to_string(associated)}});
}

// 参数 text/width 为卡片名称和最大像素宽度；UTF-8 截断后保留省略号。
std::string EllipsizeText(const std::string& text,float width) {
    if(width<=0 || ImGui::CalcTextSize(text.c_str()).x<=width) return text;
    std::string clipped=text;
    const std::string suffix="…";
    while(!clipped.empty() && ImGui::CalcTextSize((clipped+suffix).c_str()).x>width) {
        size_t at=clipped.size()-1;
        while(at>0 && (static_cast<unsigned char>(clipped[at])&0xC0)==0x80) --at;
        clipped.resize(at);
    }
    return clipped.empty()?suffix:clipped+suffix;
}

// 参数 part 为道具部位，返回子标签顺序（头0、脸1、胸口2、背部3）；非四部位返回-1。
int PartSlot(CustomizationPart part) {
    return part==CustomizationPart::Head?0:part==CustomizationPart::Face?1:part==CustomizationPart::Neck?2:part==CustomizationPart::Back?3:-1;
}
// 参数 domain/part 为领域与道具部位，返回状态下标：0 模型、1 发型、2～5 四个道具子标签。
size_t SlotOf(CustomizationDomain domain,CustomizationPart part) {
    if(domain==CustomizationDomain::Models) return 0;
    if(domain==CustomizationDomain::Hair) return 1;
    return 2+static_cast<size_t>(std::max(0,PartSlot(part)));
}
// 卡片几何：图片区高度、名称行与信息行偏移及整卡高度。
struct CardMetrics {float image,name,detail,card;};
// 参数 domain/width/part 为领域、实际卡宽与道具部位；按内容形状统一行高，发型保留完整半身缩略图空间。
CardMetrics MetricsFor(CustomizationDomain domain,float width,CustomizationPart part) {
    if(domain==CustomizationDomain::Models) return {UiScaled(kPreviewHeight),UiScaled(290.0f),UiScaled(315.0f),UiScaled(kCardHeight)};
    const float line=ImGui::GetTextLineHeight();
    const float pad=UiScaled(8.0f),gap=UiScaled(4.0f);
    const float text=pad+line+gap+line+pad;
    const bool hair=domain==CustomizationDomain::Hair;
    // 真实发型资源是半身肖像，旧0.78过扁；背部翅膀等需要比眼镜、胸针更高的完整轮廓空间。
    const float ratio=hair?1.0f:part==CustomizationPart::Back?0.88f:part==CustomizationPart::Head?0.80f:0.72f;
    const float image=std::clamp(width*ratio,UiScaled(hair?210.0f:160.0f),UiScaled(hair?250.0f:225.0f));
    return {image,image+pad,image+pad+line+gap,image+text};
}

// 参数 text 为下拉框要完整显示的文字，返回所需宽度。
float ComboWidthFor(const char* text) {
    return ImGui::CalcTextSize(text).x+ImGui::GetFrameHeight()+ImGui::GetStyle().FramePadding.x+UiScaled(4.0f);
}

// 参数 domain 为当前领域，返回状态提示中的项目名词。
const char* DomainNoun(CustomizationDomain domain) {
    return Tr(domain==CustomizationDomain::Models?Tx::item_module:domain==CustomizationDomain::Hair?Tx::item_hair:Tx::item_accessory);
}

// 参数 domain 为当前领域；返回卡片人物列，模型沿用原生模型页分类，发型与道具显示原始人物。
CustomizationCharacter DisplayCharacter(CustomizationDomain domain,const CustomizationItem& item) {
    return domain==CustomizationDomain::Models?ModuleSearchCharacter(item.character):item.character;
}

// 参数 catalog/item 为目录与实体，返回唯一的简短有效来源：官方表统一为“官方”，Mod 只显示其名称。
std::string SourceShortLabel(const CustomizationCatalog& catalog,const CustomizationItem& item) {
    if(item.definitionSource.starts_with("official:")) return Tr(Tx::source_official);
    auto source=std::find_if(catalog.sources.begin(),catalog.sources.end(),[&](const auto& value){return value.id==item.definitionSource;});
    return source==catalog.sources.end()?item.definitionSource:source->name;
}

// 参数 view/state/item/action/origin 为当前领域、结果状态、目标实体、动作及输入来源；领域与部位由实体推导。
CustomizationLocateRequest MakeRequest(CustomizationView& view,const CustomizationView::ModeState& state,const CustomizationItem& item,CustomizationAction action,CustomizationOrigin origin) {
    CustomizationLocateRequest request;
    request.key=item.key;request.domain=view.domain;request.part=item.part;
    request.character=DisplayCharacter(view.domain,item);
    request.catalogFingerprint=view.catalog->catalogFingerprint;
    request.uiGeneration=view.generation;
    request.serial=++view.locateSerial;
    request.queryRevision=state.revision;request.action=action;request.origin=origin;
    return request;
}

// 参数 view/item/preview 为悬浮详情绘制对象与当前图片快照。
void DrawItemDetails(CustomizationView& view,const CustomizationItem& item,const CustomizationPreview& preview) {
    (void)preview;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize()*24);
    ImGui::TextUnformatted(item.name.c_str());
    // 悬浮提示只保留必要人物／部位、ID 与一个简短有效来源；完整贡献链见选项中的开发诊断。
    if(view.domain!=CustomizationDomain::Models) {
        std::string facts=view.domain==CustomizationDomain::Hair?std::string(CustomizationCharacterName(item.character)):std::string(CustomizationPartName(item.part));
        facts+=" · ID "+std::to_string(item.key.id);
        if(view.catalog) facts+=" · "+SourceShortLabel(*view.catalog,item);
        ImGui::TextDisabled("%s",facts.c_str());
    }
    const auto reasons=view.State().recommendationReasons.find(item.key);
    if(reasons!=view.State().recommendationReasons.end()) for(const auto& reason:reasons->second) ImGui::TextWrapped("%s",Trf(Tx::card_recommended_song,{{"song",reason}}).c_str());
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

// 参数 preview 为已知精灵尺寸；判断是否适合占用两列。
bool IsWidePreview(const CustomizationPreview& preview) {
    return preview.width>0 && preview.height>0 && float(preview.width)/float(preview.height)>=kWideAspectThreshold;
}

// 参数 view/state/previews/availableWidth 为当前视图、筛选结果、轻量图片元信息和网格宽度。
void BuildGridLayout(CustomizationView& view,CustomizationView::ModeState& state,const std::vector<CustomizationPreview>& previews,float availableWidth) {
    const float spacing=UiScaled(kGridGap);
    const float minCardWidth=UiScaled(kMinimumCardWidth);
    const float width=std::max(1.0f,availableWidth);
    int nextColumns=std::max(1,static_cast<int>((width+spacing)/(minCardWidth+spacing)));
    nextColumns=std::min(nextColumns,8);
    const float nextCardWidth=std::max(1.0f,(width-spacing*(nextColumns-1))/nextColumns);
    const auto metrics=MetricsFor(view.domain,nextCardWidth,view.accessoryPart);
    const float nextRowHeight=metrics.card+ImGui::GetStyle().ItemSpacing.y;
    std::vector<int> spans(state.results.size(),1);
    // 只有模型宽图跨列；同一发型或道具子标签保持统一单列卡片与行高，避免逐卡跳动。
    if(nextColumns>=2 && view.domain==CustomizationDomain::Models) for(size_t i=0;i<state.results.size() && i<previews.size();++i) {
        if(IsWidePreview(previews[i])) spans[i]=2;
    }

    const bool topologyChanged=view.previousLayoutColumns!=nextColumns || view.previousLayoutSpans!=spans;
    if(topologyChanged) {
        view.ResetBodyClick();
        state.scroll=true;
        ClearHoveredItem(view);
    }
    view.previousLayoutColumns=nextColumns;
    view.previousLayoutSpans=std::move(spans);
    view.columns=nextColumns;
    view.cardWidth=nextCardWidth;
    view.cardHeight=metrics.card;view.imageHeight=metrics.image;view.nameOffset=metrics.name;view.detailOffset=metrics.detail;
    view.rowHeight=nextRowHeight;
    view.gridCells.clear();
    view.gridRows.clear();

    int row=0,column=0;
    view.gridRows.emplace_back();
    for(size_t index=0;index<state.results.size();++index) {
        const int span=view.previousLayoutSpans[index];
        if(column+span>view.columns) {
            ++row;column=0;view.gridRows.emplace_back();
        }
        const float cellWidth=span*view.cardWidth+(span-1)*spacing;
        CustomizationView::GridCell cell;
        cell.resultIndex=index;cell.row=row;cell.startColumn=column;cell.span=span;
        cell.center={column*(view.cardWidth+spacing)+cellWidth*0.5f,row*view.rowHeight+view.cardHeight*0.5f};
        const size_t cellIndex=view.gridCells.size();
        view.gridCells.push_back(cell);view.gridRows.back().push_back(cellIndex);
        column+=span;
        if(column>=view.columns && index+1<state.results.size()) {++row;column=0;view.gridRows.emplace_back();}
    }
    if(view.gridRows.size()==1 && view.gridRows.front().empty()) view.gridRows.clear();
}

// 参数 view/state/action 为当前卡片几何、游标和方向动作；按最近可见矩形移动选择。
bool NavigateGridGeometry(CustomizationView& view,CustomizationView::ModeState& state,CustomizationNavigation action) {
    if(view.gridCells.empty()) {state.cursor={};return false;}
    state.cursor.selected=std::min(state.cursor.selected,view.gridCells.size()-1);
    if(action==CustomizationNavigation::Home) state.cursor.selected=0;
    else if(action==CustomizationNavigation::End) state.cursor.selected=view.gridCells.size()-1;
    else {
        const auto current=view.gridCells[state.cursor.selected];
        const bool horizontal=action==CustomizationNavigation::Left || action==CustomizationNavigation::Right;
        const bool page=action==CustomizationNavigation::PageUp || action==CustomizationNavigation::PageDown;
        if(action!=CustomizationNavigation::Up && action!=CustomizationNavigation::Down && !horizontal && !page) return false;
        const float direction=(action==CustomizationNavigation::Left || action==CustomizationNavigation::Up || action==CustomizationNavigation::PageUp)?-1.0f:1.0f;
        const float pageOffset=page?std::max(1,view.pageRows)*view.rowHeight:0.0f;
        const ImVec2 target={current.center.x,current.center.y+direction*pageOffset};
        float best=std::numeric_limits<float>::max();
        size_t bestIndex=state.cursor.selected;
        for(size_t i=0;i<view.gridCells.size();++i) {
            if(i==state.cursor.selected) continue;
            const auto candidate=view.gridCells[i];
            const float dx=candidate.center.x-current.center.x;
            const float dy=candidate.center.y-current.center.y;
            const float primary=horizontal?dx:dy;
            if(primary*direction<=0.5f) continue;
            const float offsetX=candidate.center.x-target.x;
            const float offsetY=candidate.center.y-target.y;
            const float score=horizontal?(dx*dx+dy*dy*4.0f):(offsetY*offsetY+offsetX*offsetX*1.35f);
            if(score<best) {best=score;bestIndex=i;}
        }
        if(bestIndex==state.cursor.selected) return false;
        state.cursor.selected=bestIndex;
    }
    state.cursor.intendedColumn=view.gridCells[state.cursor.selected].startColumn;
    state.scroll=true;
    return true;
}

// 参数 view/state 为当前服装快照和等待中的 Enter 请求；只在最新搜索完成后提交稳定身份。
void SubmitPendingLocate(CustomizationView& view,CustomizationView::ModeState& state) {
    if(!state.locateRequested) return;
    if(view.locateRequestRevision!=state.revision) {state.locateRequested=false;state.detailsRequested=false;state.details=false;return;}
    if(view.composing || view.SearchPending()) return;
    state.locateRequested=false;state.detailsRequested=false;
    if(!view.catalog || state.results.empty()) {state.details=false;view.status=Trf(Tx::locate_no_match,{{"item",DomainNoun(view.domain)}});return;}
    if(view.catalogRequiresRestart) {view.status=Tr(Tx::locate_catalog_changed);return;}
    state.cursor.selected=std::min(state.cursor.selected,state.results.size()-1);
    auto target=state.results[state.cursor.selected];
    if(view.pendingLocateKey) {
        const auto found=std::find_if(state.results.begin(),state.results.end(),[&](size_t index){return view.catalog->items[index].key==*view.pendingLocateKey;});
        view.pendingLocateKey.reset();
        if(found==state.results.end()) {view.status=Tr(Tx::locate_target_gone);return;}
        target=*found;
    }
    const auto& item=view.catalog->items[target];
    if(view.BrowseOnly(item)) {view.status=Tr(Tx::locate_browse_only);return;}
    // 模型请求只交给模型定位器；发型与道具交给独立后端，避免照搬模型命令或布局。
    const bool models=view.domain==CustomizationDomain::Models;
    const auto& submit=models?view.submitModuleLocate:view.submitItemRequest;
    if(!submit) {view.status=Tr(models?Tx::locate_module_unavailable:Tx::locate_unsupported);return;}
    const bool keyboard=view.locateOrigin==CustomizationOrigin::Keyboard;
    // 第一下尚在等待查询时 enterKey 为空，两下目标相同；否则第二下必须落在第一下的同一项目和查询上。
    const bool twice=keyboard && view.enterDouble
        && (!view.enterKey || (*view.enterKey==item.key && view.enterDomain==view.domain && view.enterRevision==state.revision));
    if(keyboard) {view.enterKey=item.key;view.enterDomain=view.domain;view.enterRevision=state.revision;view.enterDouble=false;}
    auto request=MakeRequest(view,state,item,CustomizationAction::Locate,twice?CustomizationOrigin::CardDoubleClick:view.locateOrigin);
    if(twice) {
        request.firstClickKey=item.key;request.firstClickDomain=view.domain;request.firstClickRevision=state.revision;
    } else if(request.origin==CustomizationOrigin::CardDoubleClick) {
        request.firstClickKey=view.bodyClickKey;request.firstClickDomain=view.bodyClickDomain;request.firstClickRevision=view.bodyClickRevision;
    }
    view.status=Tr(Tx::locate_submitted);
    try {submit(request);}
    catch(...) {view.status=Tr(Tx::locate_submit_failed);}
}

// 参数 view 为当前来源快照；统计每个来源参与的不同实体数量，不重复计算贡献字段。
void BuildSourceAssociationCounts(CustomizationView& view) {
    for(auto& counts:view.sourceAssociationCounts) counts.clear();
    if(!view.catalog) return;
    for(const auto& item:view.catalog->items) {
        const auto domain=CustomizationItemDomain(item);if(!domain) continue;
        const size_t mode=SlotOf(*domain,item.part);
        std::set<std::string> uniqueSources;
        for(const auto& contribution:item.sources) uniqueSources.insert(contribution.source);
        for(const auto& source:uniqueSources) ++view.sourceAssociationCounts[mode][source];
    }
}
}

// 参数无；初始化模型、发型与自定义道具各自的查询领域，首次人物均为全部。
CustomizationView::CustomizationView() {
    states[0].query.domain=CustomizationDomain::Models;states[1].query.domain=CustomizationDomain::Hair;
    // 道具四个子标签各自固定部位；道具不按人物区分，不提供人物筛选。
    const CustomizationPart parts[]={CustomizationPart::Head,CustomizationPart::Face,CustomizationPart::Neck,CustomizationPart::Back};
    for(size_t n=0;n<4;++n) {states[2+n].query.domain=CustomizationDomain::Accessories;states[2+n].query.part=parts[n];}
    for(auto& state:states) state.query.character.reset();
    status=Tr(Tx::catalog_status_not_loaded);
}

// 参数 h/g 为插件和游戏目录；已有加载任务时不重复启动。
void CustomizationView::Refresh(const fs::path& h,const fs::path& g) {
    ResetBodyClick();
    if(invalidateModuleLocate) invalidateModuleLocate();
    home=h;game=g;
    if(pending.valid()) return;
    status=Tr(Tx::catalog_status_loading);
    // 物品名称跟随 Mod 界面语言，显示与检索使用同一份目录。
    const std::string language=GameTableLanguage();
    pending=std::async(std::launch::async,[h,g,language]{return LoadCustomizationCatalog(h,g,language);});
}

// 参数 h/g 为插件和游戏目录；仅在首次进入时异步启动加载。
void CustomizationView::EnsureLoaded(const fs::path& h,const fs::path& g) {
    if(!catalog && !pending.valid()) Refresh(h,g);
}

// 接收异步快照和查询结果，并调度最新修订；全过程不等待后台任务。
void CustomizationView::Poll() {
    SyncSinger(false);
    const auto recommendations=recommendationProvider?recommendationProvider():nullptr;
    const auto recommendationGeneration=recommendations?recommendations->generation:0;
    std::string criteriaKey=songCriteria.pack+"|"+std::to_string(songCriteria.style)+"|"+std::to_string(songCriteria.difficulty)+"|"+std::to_string(static_cast<int>(songCriteria.sortColumn))+"|"+std::to_string(static_cast<int>(songCriteria.sortDirection))+"|"+std::to_string(songCriteria.modMode)+"|"+std::to_string(songCriteria.favoritesOnly);
    if(songCriteria.favoritesOnly) for(int id:songFavorites) criteriaKey+='|'+std::to_string(id);
    if(observedSongCatalog!=songCatalog || observedRecommendationGeneration!=recommendationGeneration || observedSongCriteria!=criteriaKey) {
        observedSongCatalog=songCatalog;observedRecommendationGeneration=recommendationGeneration;observedSongCriteria=std::move(criteriaKey);
        // 模型与发型都依赖推荐快照；数据更新时分别作废旧查询，避免发型继续显示上一次歌曲推荐。
        for(size_t slot:{size_t(0),size_t(1)}) {auto& state=states[slot];++state.revision;state.due={};state.locateRequested=state.detailsRequested=false;}
        ResetBodyClick();if(invalidateModuleLocate) invalidateModuleLocate();
    }
    if(pending.valid() && pending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto next=std::make_shared<CustomizationCatalog>(pending.get());
            if(!hasInitialCatalogFingerprint) {
                initialCatalogFingerprint=next->catalogFingerprint;
                hasInitialCatalogFingerprint=true;
            } else if(next->catalogFingerprint!=initialCatalogFingerprint) {
                catalogRequiresRestart=true;
            }
            catalogRequiresRestart=catalogRequiresRestart || next->stale;
            catalog=next;
            if(onCatalogChanged) onCatalogChanged(catalog);
            ResetBodyClick();
            ++generation;
            gridCells.clear();gridRows.clear();
            BuildSourceAssociationCounts(*this);
            ClearHoveredItem(*this);
            for(auto& state:states) {
                state.results.clear();state.cursor={};state.details=false;state.detailsRequested=false;state.locateRequested=false;
                state.recommendationReasons.clear();state.recommendationWarnings.clear();state.matchedSongs=0;
                ++state.revision;state.applied=0;state.due={};state.scroll=true;
            }
            status.clear();
            if(catalogRequiresRestart) status=Tr(Tx::catalog_status_stale);
        } catch(...) {status=Tr(Tx::catalog_status_load_failed);}
    }
    ConsumeSearchReply(searching,[&](SearchReply reply) {
            auto& state=states[reply.mode];
            if(reply.generation==generation && reply.revision==state.revision) {
                const auto publishStart=PerformanceNow();
                ResetBodyClick();
                std::optional<CustomizationKey> previous;
                if(catalog && state.cursor.selected<state.results.size()) previous=catalog->items[state.results[state.cursor.selected]].key;
                state.results=std::move(reply.results);state.applied=reply.revision;state.cursor={};
                state.recommendationReasons=std::move(reply.recommendations.reasons);
                state.recommendationWarnings=std::move(reply.recommendations.unresolved);state.matchedSongs=reply.recommendations.matchedSongs;
                if(previous) {
                    auto selected=std::find_if(state.results.begin(),state.results.end(),[&](size_t index){return catalog->items[index].key==*previous;});
                    if(selected!=state.results.end()) state.cursor.selected=static_cast<size_t>(selected-state.results.begin());
                }
                state.scroll=true;state.locateRequested=state.locateRequested && !state.results.empty();
                if(!state.locateRequested) {state.detailsRequested=false;state.details=false;}
                if(reply.mode==Slot()) {gridCells.clear();gridRows.clear();}
                ClearHoveredItem(*this);
                performance->Query(reply.mode==0?"服装":reply.mode==1?"发型":"道具",reply.revision,reply.timing,PerformanceNow()-publishStart);
            }
    },[&] {
            auto& state=states[runningMode];
            if(runningGeneration==generation && runningRevision==state.revision) {
                status=Tr(Tx::catalog_status_search_failed);
                state.recommendationReasons.clear();state.recommendationWarnings.clear();state.matchedSongs=0;
                state.applied=state.revision;state.results.clear();state.cursor={};state.locateRequested=false;state.detailsRequested=false;
                if(runningMode==Slot()) {gridCells.clear();gridRows.clear();}
                ClearHoveredItem(*this);
            }
    });
    if(catalog && !searching.valid() && !composing) {
        const size_t active=Slot();
        for(size_t n=0;n<states.size();++n) {
            const size_t mode=(active+n)%states.size();
            const auto& state=states[mode];
            if(!SearchDue(state.revision,state.applied,state.due,composing)) continue;
            auto snapshot=catalog;auto criteria=state.query;auto revision=state.revision,snapshotGeneration=generation;
            auto songs=songCatalog;auto songQuery=songCriteria;auto favorites=songFavorites;
            runningMode=mode;runningRevision=revision;runningGeneration=snapshotGeneration;
            auto timing=state.searchTiming;timing.submitted=PerformanceNow();
            searching=searchExecutor->Submit([snapshot,criteria,revision,snapshotGeneration,mode,timing,songs,songQuery,favorites,recommendations]() mutable {
                timing.started=PerformanceNow();auto combined=SearchModulesWithSongs(*snapshot,criteria,songs.get(),songQuery,favorites,recommendations.get());timing.finished=PerformanceNow();
                auto results=std::move(combined.items);
                return SearchReply{mode,revision,snapshotGeneration,std::move(results),timing,std::move(combined)};
            });
            break;
        }
    }
}

// 参数 value 为模型、发型或自定义道具领域；切换时保留各自查询并清理旧悬浮与待提交动作，不操作游戏页面。
void CustomizationView::SetDomain(CustomizationDomain value) {
    if(value==domain) return;
    ResetBodyClick();
    if(invalidateModuleLocate) invalidateModuleLocate();
    State().locateRequested=false;State().detailsRequested=false;State().details=false;
    domain=value;
    State().focus=true;
    textNavigation=gridNavigation=controlNavigation=false;
    gridCells.clear();gridRows.clear();previousLayoutColumns=0;previousLayoutSpans.clear();
    ClearHoveredItem(*this);
}

// 参数context只用于说明当前游戏角色；打开窗口不覆盖用户的角色、来源、查询或排序。
void CustomizationView::OnOpen(std::optional<CustomizationContext> context) {
    ResetBodyClick();
    if(invalidateModuleLocate) invalidateModuleLocate();
    const bool known=context && context->verified && context->character!=CustomizationCharacter::Unknown && context->character!=CustomizationCharacter::All;
    contextReason=Tr(known?Tx::catalog_context_known:Tx::catalog_context_unknown);
    for(auto& state:states) {
        state.locateRequested=false;state.detailsRequested=false;state.details=false;state.focus=true;
    }
    textNavigation=true;gridNavigation=controlNavigation=false;
    ClearHoveredItem(*this);
    // 每次打开都按当前实际歌者重设发型默认筛选，不沿用上一次浏览分类。
    SyncSinger(true);
}

// 参数 opening 为是否由打开面板触发；只读同步，不调用游戏函数。
void CustomizationView::SyncSinger(bool opening) {
    auto next=singerProvider?singerProvider():std::nullopt;
    const uint64_t nextGeneration=next?next->generation:0;
    const bool changed=nextGeneration!=observedSingerGeneration;
    singer=std::move(next);observedSingerGeneration=nextGeneration;
    // 实际歌者改变时同步上下文并取消旧操作；旧首击也失效。
    if(changed && !opening) {ResetBodyClick();if(invalidateModuleLocate) invalidateModuleLocate();}
    if(opening) hairFollowsSinger=true;
    if(!opening && !(changed && hairFollowsSinger)) return;
    auto& hair=states[1];
    const std::optional<CustomizationCharacter> wanted=singer?std::optional(singer->character):std::nullopt;
    if(hair.query.character==wanted) return;
    hair.query.character=wanted;++hair.revision;hair.due={};hair.locateRequested=hair.detailsRequested=false;hair.details=false;hair.scroll=true;
    if(domain==CustomizationDomain::Hair) {ResetBodyClick();ClearHoveredItem(*this);}
}

// 参数 value 为人物筛选；发型手动选择后不再跟随实际歌者，直到下次打开。
void CustomizationView::SetCharacterFilter(std::optional<CustomizationCharacter> value) {
    if(domain==CustomizationDomain::Hair) hairFollowsSinger=false;
    State().query.character=value;QueueSearch(false);
}

// 参数 item 为卡片实体；当前歌者未知时不判定为只读，跨页后由后端按实际歌者重验。
bool CustomizationView::BrowseOnly(const CustomizationItem& item) const {
    return domain==CustomizationDomain::Hair && singer && item.part==CustomizationPart::Hair
        && item.character!=singer->character && item.character!=CustomizationCharacter::All;
}

// 参数 debounce 为是否等待连续输入短暂停止；新条件会取消旧Enter和旧悬浮详情。
void CustomizationView::QueueSearch(bool debounce) {
    ResetBodyClick();
    if(invalidateModuleLocate) invalidateModuleLocate();
    auto& state=State();
    const bool sameFrameRequest=state.locateRequested && locateRequestFrame==drawFrame;
    state.query.modMode=false;
    state.query.text=state.input;++state.revision;
    state.due=SearchDeadline(debounce);
    state.searchTiming.changed=PerformanceNow();state.searchTiming.due=state.searchTiming.changed+(debounce?kSearchDebounce.count():0);
    if(sameFrameRequest) locateRequestRevision=state.revision;
    else {state.locateRequested=false;state.detailsRequested=false;}
    state.details=false;
    state.scroll=true;status.clear();
    ClearHoveredItem(*this);
}

// 判断当前模式是否仍在等待目录或最新查询的结果。
bool CustomizationView::SearchPending() const {
    return !catalog || State().revision!=State().applied;
}

// 参数 action 为方向动作；宽图卡片按当前绘制的实际中心点寻找同向最近目标。
bool CustomizationView::Navigate(CustomizationNavigation action) {
    if(!WantsListNavigation() || SearchPending()) return false;
    const auto previous=State().cursor.selected;
    const bool moved=NavigateGridGeometry(*this,State(),action);
    if(!State().results.empty()) {requestGridFocus=true;gridNavigation=true;textNavigation=false;}
    if(previous!=State().cursor.selected && invalidateModuleLocate) invalidateModuleLocate();
    return moved;
}

// 文本框和单一卡片焦点可接收上下；下拉框或操作按钮保留控件行为。
bool CustomizationView::WantsListNavigation() const {
    return !composing && !controlNavigation && (textNavigation || gridNavigation);
}

// 与歌曲搜索一致：文本或卡片焦点均可用左右浏览结果，其他控件保留自身导航。
bool CustomizationView::WantsHorizontalNavigation() const {
    return WantsListNavigation();
}

// Enter 在文本或单一卡片焦点下，等待最新搜索修订后提交当前领域所选项目；单次 Enter 不获得跨页权限。
void CustomizationView::RequestDetails(bool doubled) {
    if(composing) return;
    auto& state=State();
    pendingLocateKey.reset();locateOrigin=CustomizationOrigin::Keyboard;ResetBodyClick();
    enterDouble=doubled;
    if(!doubled) enterKey.reset();
    state.detailsRequested=true;state.locateRequested=true;locateRequestRevision=state.revision;locateRequestFrame=drawFrame+1;
    state.due=std::chrono::steady_clock::now();
}

// 参数 key 为点击卡片或定位按钮时的稳定身份，所有点击入口共用同一请求路径。
void CustomizationView::RequestLocate(const CustomizationKey& key,CustomizationOrigin origin) {
    auto& state=State();
    if(composing || !catalog || SearchPending()) return;
    auto selected=std::find_if(state.results.begin(),state.results.end(),[&](size_t index){return catalog->items[index].key==key;});
    if(selected==state.results.end()) {status=Trf(Tx::locate_selected_gone,{{"item",DomainNoun(domain)}});return;}
    state.cursor.selected=static_cast<size_t>(selected-state.results.begin());
    // 其他角色发型只读：单击、双击、底栏与外部入口都只改变搜索选择。
    if(BrowseOnly(catalog->items[*selected])) {status=Tr(Tx::locate_browse_only);ResetBodyClick();return;}
    pendingLocateKey=key;locateOrigin=origin;
    state.locateRequested=true;
    state.detailsRequested=true;
    locateRequestRevision=state.revision;locateRequestFrame=drawFrame;
    state.due=std::chrono::steady_clock::now();
}

// 清除主体双击链，不改变已经提交的原生事务。
void CustomizationView::ResetBodyClick() {
    bodyClickKey.reset();bodyClickRevision=bodyClickGeneration=0;bodyClickTime=-1;bodyDoubleClick=false;
}

// 参数 key/action 直接来自当前卡片按钮；拒绝过期结果及未认证能力。
void CustomizationView::RequestAction(const CustomizationKey& key,CustomizationAction action) {
    ResetBodyClick();
    if(composing || SearchPending() || catalogRequiresRestart || !catalog || action==CustomizationAction::Locate) return;
    if(action==CustomizationAction::Remove && domain==CustomizationDomain::Models) return;
    const auto found=std::find_if(State().results.begin(),State().results.end(),[&](size_t index){return catalog->items[index].key==key;});
    if(found==State().results.end()) {status=Tr(Tx::locate_action_target_gone);return;}
    if(BrowseOnly(catalog->items[*found])) {status=Tr(Tx::locate_browse_only);return;}
    const auto capability=actionCapability?actionCapability(key):CustomizationActionCapability{};
    // 按钮永远不跨页：不在目标原生页时只提示双击主体，既不排队导航也不改变搜索选择。
    if(!capability.targetPage) {status=Trf(Tx::locate_open_page_first,{{"page",CustomizationDomainPageName(domain)}});return;}
    if(capability.busy || (action==CustomizationAction::Preview?!capability.preview:action==CustomizationAction::Remove?!capability.remove:!capability.equip)) {
        status=action==CustomizationAction::Preview?capability.previewReason:capability.equipReason;return;
    }
    const bool models=domain==CustomizationDomain::Models;
    const auto& submit=models?submitModuleAction:submitItemRequest;
    if(!submit) {status=Tr(models?Tx::locate_module_action_unavailable:Tx::locate_unsupported);return;}
    auto request=MakeRequest(*this,State(),catalog->items[*found],action,CustomizationOrigin::HoverButton);
    request.contextGeneration=capability.contextGeneration;request.slot=capability.slot;
    request.scope=capability.scope;request.nativeScope=capability.nativeScope;
    submit(request);
}

// 参数 action 为预览或换装；已装备的发型与道具和卡片按钮一样改为卸除。
void CustomizationView::RequestSelectedAction(CustomizationAction action) {
    const auto& state=State();
    if(!catalog || state.results.empty()) return;
    const auto& item=catalog->items[state.results[std::min(state.cursor.selected,state.results.size()-1)]];
    if(action==CustomizationAction::Equip && domain!=CustomizationDomain::Models && actionCapability && actionCapability(item.key).equipped) action=CustomizationAction::Remove;
    RequestAction(item.key,action);
}

// Esc 优先取消尚未提交的定位请求；否则交由共享搜索窗口关闭。
bool CustomizationView::HandleEscape() {
    auto& state=State();
    if(state.locateRequested || state.detailsRequested || state.details) {
        const bool pendingRequest=state.locateRequested || state.detailsRequested;
        state.locateRequested=false;state.detailsRequested=false;state.details=false;
        status=Trf(pendingRequest?Tx::locate_cancelled_pending:Tx::locate_closed_details,{{"item",DomainNoun(domain)}});
        return true;
    }
    return false;
}

// 返回当前模式的可变状态，供桥接和绘制逻辑使用。
CustomizationView::ModeState& CustomizationView::State() {return states[Slot()];}

// 返回当前领域与道具子标签的状态下标。
size_t CustomizationView::Slot() const {return SlotOf(domain,accessoryPart);}

// 参数 value 为道具子标签；与切换领域相同地清理首击、悬浮与待提交请求，不触发原生部位切换。
void CustomizationView::SetAccessoryPart(CustomizationPart value) {
    if(PartSlot(value)<0 || value==accessoryPart) return;
    ResetBodyClick();
    if(invalidateModuleLocate) invalidateModuleLocate();
    State().locateRequested=false;State().detailsRequested=false;State().details=false;
    accessoryPart=value;
    State().focus=true;
    textNavigation=gridNavigation=controlNavigation=false;
    gridCells.clear();gridRows.clear();previousLayoutColumns=0;previousLayoutSpans.clear();
    ClearHoveredItem(*this);
}

// 返回当前模式的只读状态。
const CustomizationView::ModeState& CustomizationView::State() const {return states[Slot()];}

// 在共享搜索窗口内绘制紧凑条件栏、可换行预览网格、悬浮详情与底部定位区。
void CustomizationView::Draw() {
    ++drawFrame;
    Poll();
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)) suppressActionRelease=false;
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) ResetBodyClick();
    if(composing) ResetBodyClick();
    const bool models=domain==CustomizationDomain::Models;
    ImGui::PushID(models?"custom-module":domain==CustomizationDomain::Hair?"custom-hair":"custom-accessory");
    // 自定义道具第二级标签：头｜脸｜胸口｜背部，每次只展示一个部位；先于取用状态绘制，避免切换后沿用旧状态引用。
    if(domain==CustomizationDomain::Accessories) {
        // 子标签高度小于主标签，单独设置垂直内边距和对齐，给底部选中线留出空间。
        const float subHeight=UiScaled(30.0f),subGap=UiScaled(4.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ImGui::GetStyle().FramePadding.x,0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign,ImVec2(0.5f,0.42f));
        for(auto part:{CustomizationPart::Head,CustomizationPart::Face,CustomizationPart::Neck,CustomizationPart::Back}) {
            if(part!=CustomizationPart::Head) ImGui::SameLine(0,subGap); else ImGui::SetCursorPosX(ImGui::GetCursorPosX()+ThemedTabOverhang(subHeight));
            const bool selected=accessoryPart==part;
            const std::string label=std::string(CustomizationPartName(part))+"##accessory-part";
            if(ThemedTabButton(label.c_str(),selected,ImVec2(std::max(UiScaled(72.0f),ImGui::CalcTextSize(label.c_str(),nullptr,true).x+UiScaled(24.0f)),subHeight))) SetAccessoryPart(part);
        }
        ImGui::PopStyleVar(2);
    }
    auto& state=State();
    const float availableWidth=ImGui::GetContentRegionAvail().x;
    const bool splitFilters=availableWidth<UiScaled(680.0f);
    ImGui::SetNextItemWidth(-1);
    if(state.focus) {ImGui::SetKeyboardFocusHere();state.focus=false;}
    const char* hint=Tr(models?Tx::catalog_hint_module:domain==CustomizationDomain::Hair?Tx::catalog_hint_hair:Tx::catalog_hint_accessory);
    if(ImGui::InputTextWithHint("##item-search",hint,state.input,sizeof(state.input),ImGuiInputTextFlags_CallbackAlways,ApplySearchTextRequest,&state.text)) QueueSearch(true);
    state.text.cursorMove=0;
    textNavigation=ImGui::IsItemActive() || ImGui::IsItemFocused();
    // 自定义道具不按人物区分，不显示人物筛选；四个部位子标签就是主要分类。
    if(domain!=CustomizationDomain::Accessories) {
        DrawSearchGroupLabel(Tr(Tx::filter_character));
        const float characterWidth=std::max({std::min(UiScaled(142.0f),std::max(UiScaled(90.0f),availableWidth-UiScaled(110.0f))),ComboWidthFor(Tr(Tx::filter_all_characters)),ComboWidthFor(Tr(Tx::character_extra))});
        ImGui::SetNextItemWidth(characterWidth);
        const char* character=state.query.character?CustomizationCharacterName(*state.query.character):Tr(Tx::filter_all_characters);
        if(ImGui::BeginCombo("##character",character)) {
            if(ImGui::Selectable(Tr(Tx::filter_all_characters),!state.query.character)) SetCharacterFilter(std::nullopt);
            std::vector<CustomizationCharacter> characters={CustomizationCharacter::Miku,CustomizationCharacter::Rin,CustomizationCharacter::Len,CustomizationCharacter::Luka,CustomizationCharacter::Kaito,CustomizationCharacter::Meiko,CustomizationCharacter::Derived,CustomizationCharacter::Random};
            // 发型按原始人物浏览，不套用模型页的衍生／随机分类。
            if(!models) {characters.clear();for(int n=0;n<10;++n) characters.push_back(static_cast<CustomizationCharacter>(n));}
            for(auto value:characters) {
                // 发型列表标出当前实际歌者；选择其他角色只是浏览，不切换歌者或槽位。
                const bool current=!models && singer && singer->character==value;
                const std::string label=std::string(CustomizationCharacterName(value))+(current?Tr(Tx::filter_current_singer):"")+"##character-"+std::to_string(static_cast<int>(value));
                if(ImGui::Selectable(label.c_str(),state.query.character==value)) SetCharacterFilter(value);
            }
            ImGui::EndCombo();
        }
        if(splitFilters) ImGui::NewLine(); else ImGui::SameLine();
    }
    DrawSearchGroupLabel(Tr(Tx::filter_source));
    const float sourceAvailable=ImGui::GetContentRegionAvail().x;
    const float baseSortWidth=std::min(UiScaled(130.0f),std::max(UiScaled(90.0f),availableWidth*0.34f));
    const float sortWidth=std::max({baseSortWidth,ComboWidthFor(Tr(Tx::sort_default)),ComboWidthFor(Tr(Tx::sort_name))});
    // 排序下拉框或其前后文字比中文长时，从来源下拉框让出相应宽度。
    const float trailingText=ImGui::CalcTextSize(Tr(Tx::sort_label)).x+ImGui::CalcTextSize(Tr(Tx::catalog_options)).x;
    const float sourceReserve=UiScaled(280.0f)+(sortWidth-baseSortWidth)+std::max(0.0f,trailingText-UiScaled(95.0f));
    const float sourceWidth=splitFilters?std::max(UiScaled(130.0f),sourceAvailable-UiScaled(75.0f)):std::clamp(sourceAvailable-sourceReserve,UiScaled(120.0f),UiScaled(390.0f));
    ImGui::SetNextItemWidth(sourceWidth);
    const auto& activeSourceCounts=sourceAssociationCounts[Slot()];
    std::string selectedSource=state.query.source.empty()?Tr(Tx::filter_all_sources):state.query.source=="official"?Tr(Tx::source_official):catalog?SourceFilterLabel(*catalog,state.query.source,activeSourceCounts):state.query.source;
    if(ImGui::BeginCombo("##source",selectedSource.c_str())) {
        if(ImGui::Selectable(Tr(Tx::filter_all_sources),state.query.source.empty())) {state.query.source.clear();QueueSearch(false);}
        const bool hasOfficial=std::any_of(activeSourceCounts.begin(),activeSourceCounts.end(),[](const auto& entry){return entry.first.starts_with("official:") && entry.second>0;});
        if(hasOfficial && ImGui::Selectable(Tr(Tx::source_official),state.query.source=="official")) {state.query.source="official";QueueSearch(false);}
        if(catalog) for(const auto& source:catalog->sources) {
            if(source.id.starts_with("official:")) continue;
            auto count=activeSourceCounts.find(source.id);if(count==activeSourceCounts.end() || count->second==0) continue;
            const auto label=SourceFilterLabel(*catalog,source.id,activeSourceCounts)+"##"+source.id;
            if(ImGui::Selectable(label.c_str(),state.query.source==source.id)) {state.query.source=source.id;QueueSearch(false);}
        }
        ImGui::EndCombo();
    }
    if(splitFilters) ImGui::NewLine(); else ImGui::SameLine();
    DrawSearchGroupLabel(Tr(Tx::sort_label));ImGui::SetNextItemWidth(sortWidth);
    const char* sorts[]={Tr(Tx::sort_default),Tr(Tx::sort_name),"ID"};
    if(ImGui::Combo("##sort",&state.query.sort,sorts,3)) QueueSearch(false);
    ImGui::SameLine();
    if(ImGui::Button(Tr(Tx::catalog_options))) ImGui::OpenPopup("##catalog-options");
    ImGui::SetNextWindowSizeConstraints({UiScaled(320.0f),0},{UiScaled(600.0f),UiScaled(420.0f)});
    if(ImGui::BeginPopup("##catalog-options")) {
        ImGui::TextUnformatted(Tr(Tx::catalog_preview_style));ImGui::SameLine();ImGui::SetNextItemWidth(UiScaled(150.0f));
        int previewChoice=previewStyle==1?0:1;
        const char* previewStyles[]={"MEGA39","Future Tone"};
        if(ImGui::Combo("##preview-style",&previewChoice,previewStyles,2)) {previewStyle=previewChoice==0?1:2;hoveredKey.reset();}
        if(ImGui::Button(Tr(Tx::catalog_refresh))) Refresh(home,game);
        ImGui::TextDisabled("%s",contextReason.c_str());
        ImGui::Separator();
        ImGui::TextUnformatted(Tr(Tx::catalog_help_click));
        ImGui::TextUnformatted(Tr(Tx::catalog_help_action));
        ImGui::TextUnformatted(Tr(Tx::catalog_help_nav));
        ImGui::TextUnformatted(Tr(Tx::catalog_help_page));
        ImGui::Separator();
        ImGui::TextWrapped("%s",Tr(Tx::catalog_not_owned));
        if(catalog && ImGui::CollapsingHeader(Tr(Tx::catalog_diag_sources))) for(const auto& diagnostic:catalog->diagnostics) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize()*28);ImGui::TextUnformatted(diagnostic.c_str());ImGui::PopTextWrapPos();
        }
        // 完整来源贡献链只在开发诊断中按需展开，卡片与悬浮提示只保留一个简短有效来源。
        if(catalog && !state.results.empty() && ImGui::CollapsingHeader(Tr(Tx::catalog_diag_contributions))) {
            const auto& item=catalog->items[state.results[std::min(state.cursor.selected,state.results.size()-1)]];
            ImGui::PushTextWrapPos(ImGui::GetFontSize()*28);
            for(const auto& contribution:item.sources)
                ImGui::TextDisabled("%s",Trf(Tx::catalog_diag_line,{{"role",CustomizationContributionRoleName(contribution.role)},{"source",SourceLabel(*catalog,contribution.source)},{"overridden",contribution.effective?"":Tr(Tx::catalog_diag_overridden)}}).c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndPopup();
    }
    ImGui::Separator();
    auto* parent=ImGui::GetCurrentWindow();
    const std::string gridFocusLabel=Trf(Tx::catalog_results,{{"count",std::to_string(state.results.size())}})+"###结果卡片键盘焦点";
    const ImGuiID gridFocusId=parent->GetID(gridFocusLabel.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text,SearchResultTextColor());
    const bool clickedFocus=ImGui::Selectable(gridFocusLabel.c_str(),false,0,ImVec2(std::max(UiScaled(120.0f),ImGui::CalcTextSize(gridFocusLabel.c_str(),nullptr,true).x+UiScaled(8.0f)),std::max(UiScaled(22.0f),ImGui::GetTextLineHeight())));
    ImGui::PopStyleColor();
    gridNavigation=ImGui::IsItemFocused();
    if(requestGridFocus) {ImGui::ClearActiveID();ImGui::SetFocusID(gridFocusId,parent);ImGui::FocusWindow(parent);gridNavigation=true;textNavigation=false;requestGridFocus=false;}
    if(clickedFocus) {ImGui::SetFocusID(gridFocusId,parent);ImGui::FocusWindow(parent);gridNavigation=true;textNavigation=false;}
    // 键盘用户不会悬浮到按钮上，快捷键也要常驻显示；放在结果行，不占用底栏状态文字。
    ImGui::SameLine();ImGui::TextDisabled("%s",Tr(models?Tx::catalog_keys_module:Tx::catalog_keys_item));
    if(SearchPending() || composing) {ImGui::SameLine();ImGui::TextDisabled("%s",Tr(composing?Tx::catalog_composing:Tx::catalog_searching));}
    // 发型页一句话说明当前歌者；未知时只提示暂不支持预览与更换，不展开实现细节。
    if(domain==CustomizationDomain::Hair) {
        ImGui::SameLine();
        if(singer) ImGui::TextDisabled("%s",Trf(Tx::catalog_singer_current,{{"name",CustomizationCharacterName(singer->character)}}).c_str());
        else ImGui::TextDisabled("%s",Tr(Tx::catalog_singer_unknown));
    }
    if(domain!=CustomizationDomain::Accessories && state.matchedSongs && !SearchPending()) {
        ImGui::SameLine();ImGui::TextDisabled("%s",Trf(Tx::catalog_matched_songs,{{"count",std::to_string(state.matchedSongs)}}).c_str());
    }
    if(!state.recommendationWarnings.empty() && !SearchPending()) {
        ImGui::SameLine();if(ImGui::SmallButton(Tr(Tx::catalog_recommendation_notes))) ImGui::OpenPopup("##recommendation-warnings");
        if(ImGui::BeginPopup("##recommendation-warnings")) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize()*34);
            for(const auto& warning:state.recommendationWarnings) ImGui::TextWrapped("%s",warning.c_str());
            ImGui::PopTextWrapPos();ImGui::EndPopup();
        }
    }

    const float remaining=ImGui::GetContentRegionAvail().y;
    const float gridHeight=std::max(UiScaled(80.0f),remaining-UiScaled(60.0f));
    ImGui::BeginChild("##module-grid",ImVec2(0,gridHeight),false);
    float startX=ImGui::GetCursorPosX();
    float gridWidth=ImGui::GetContentRegionAvail().x;
    const float gridGap=UiScaled(kGridGap);
    if(std::abs(ImGui::GetScrollY()-gridScrollY)>1.0f) {ResetBodyClick();ClearHoveredItem(*this);}
    if(previousGridWidth>0.0f && std::abs(gridWidth-previousGridWidth)>2.0f) {ResetBodyClick();ClearHoveredItem(*this);}
    previousGridWidth=gridWidth;

    const float activeScale=CurrentUiScale();
    const bool metadataChanged=layoutRevision!=state.applied || layoutCatalogGeneration!=generation
        || layoutMetadataGeneration!=previewMetadataGeneration || layoutDomain!=domain || layoutSlot!=Slot() || layoutStyle!=previewStyle;
    if(metadataChanged) {
        ResetBodyClick();
        layoutPreviews.assign(state.results.size(),{});
        // 图片资源只认证了模型 SPR_SEL_MD；发型与道具不借用模型图片规则，统一显示占位。
        if(models && previewProvider && catalog) for(size_t i=0;i<state.results.size();++i) {
            const auto facts=previewProvider(catalog->items[state.results[i]],false);
            layoutPreviews[i].width=facts.width;layoutPreviews[i].height=facts.height;
        }
        layoutRevision=state.applied;layoutCatalogGeneration=generation;layoutMetadataGeneration=previewMetadataGeneration;
        layoutDomain=domain;layoutSlot=Slot();layoutStyle=previewStyle;
    }
    const auto& previewFacts=layoutPreviews;
    if(metadataChanged || layoutWidth!=gridWidth || std::abs(layoutScale-activeScale)>=0.005f || gridCells.size()!=state.results.size()) {
        BuildGridLayout(*this,state,previewFacts,gridWidth);layoutWidth=gridWidth;layoutScale=activeScale;
    }
    const float visibleHeight=ImGui::GetContentRegionAvail().y;
    pageRows=std::max(1,static_cast<int>(visibleHeight/rowHeight));
    if(state.scroll && !gridCells.empty()) {
        const int selectedRow=gridCells[std::min(state.cursor.selected,gridCells.size()-1)].row;
        const float top=selectedRow*rowHeight,bottom=top+cardHeight;
        const float scroll=ImGui::GetScrollY();
        if(top<scroll || cardHeight>=visibleHeight) ImGui::SetScrollY(top);
        else if(bottom>scroll+visibleHeight) ImGui::SetScrollY(std::max(0.0f,bottom-visibleHeight));
        state.scroll=false;
    }

    const CustomizationItem* detailItem=nullptr;
    CustomizationPreview detailPreview;
    bool cardClicked=false,hoveredThisFrame=false,bodyPressedThisFrame=false;
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(gridRows.size()),rowHeight);
    while(clipper.Step()) {
        for(int row=clipper.DisplayStart;row<clipper.DisplayEnd;++row) {
            const float rowY=ImGui::GetCursorPosY();
            for(const size_t cellIndex:gridRows[static_cast<size_t>(row)]) {
                const auto& cell=gridCells[cellIndex];
                const size_t index=cell.resultIndex;
                const auto& item=catalog->items[state.results[index]];
                const float x=startX+cell.startColumn*(cardWidth+gridGap);
                const float cellWidth=cell.span*cardWidth+(cell.span-1)*gridGap;
                ImGui::PushID(static_cast<int>(item.key.kind));ImGui::PushID(item.key.id);
                ImGui::SetCursorPos(ImVec2(x,rowY));
                const ImVec2 origin=ImGui::GetCursorScreenPos();
                const bool selected=state.cursor.selected==index;
                const bool hovered=ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
                    && ImGui::IsMouseHoveringRect(origin,ImVec2(origin.x+cellWidth,origin.y+cardHeight));
                const auto& navigation=*ImGui::GetCurrentContext();
                const auto previewId=ImGui::GetID("###card-preview"),equipId=ImGui::GetID("###card-equip");
                const bool actionFocused=navigation.NavWindow==ImGui::GetCurrentWindow()
                    && (navigation.NavId==previewId || navigation.NavId==equipId);
                // 三个领域都显示同构操作条；发型／道具能力未认证时按钮禁用并说明原因，悬浮本身不执行动作。
                // 其他角色发型只读：不显示更换／预览操作条，只在图片角标注一次“仅供浏览”。
                const bool browseOnly=BrowseOnly(item);
                const bool showActions=!browseOnly && (hovered || selected || actionFocused);
                const float actionHeight=UiScaled(32.0f),actionInset=UiScaled(8.0f),actionGap=UiScaled(6.0f);
                const float actionY=imageHeight-UiScaled(38.0f);
                const float actionWidth=(cellWidth-actionInset*2-actionGap)*0.5f;
                const auto& io=ImGui::GetIO();
                const bool inActionBand=showActions && io.MousePos.y>=origin.y+actionY && io.MousePos.y<origin.y+actionY+actionHeight;
                const bool inButton=inActionBand && ((io.MousePos.x>=origin.x+actionInset && io.MousePos.x<origin.x+actionInset+actionWidth)
                    || (io.MousePos.x>=origin.x+actionInset+actionGap+actionWidth && io.MousePos.x<origin.x+cellWidth-actionInset));
                const bool bodyHovered=hovered && !inButton;
                if(composing || io.AppFocusLost) ResetBodyClick();
                if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && bodyHovered && !composing && !SearchPending()) {
                    bodyPressedThisFrame=true;
                    const float dx=io.MousePos.x-bodyClickPosition.x,dy=io.MousePos.y-bodyClickPosition.y;
                    // 双击锁定 {种类,ID,领域,查询修订,目录代数}；任一变化都只算新的首击。
                    const bool same=bodyClickKey && *bodyClickKey==item.key && bodyClickDomain==domain && bodyClickRevision==state.revision
                        && bodyClickGeneration==generation && ImGui::GetTime()-bodyClickTime<io.MouseDoubleClickTime
                        && dx*dx+dy*dy<io.MouseDoubleClickMaxDist*io.MouseDoubleClickMaxDist;
                    bodyDoubleClick=same && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                    bodyClickKey=item.key;bodyClickDomain=domain;bodyClickRevision=state.revision;bodyClickGeneration=generation;
                    bodyClickTime=ImGui::GetTime();bodyClickPosition=io.MousePos;
                }
                ImGui::PushItemFlag(ImGuiItemFlags_NoNav,true);
                bool clicked=false;
                if(!showActions) clicked=ImGui::InvisibleButton("##card",ImVec2(cellWidth,cardHeight));
                else {
                    clicked=ImGui::InvisibleButton("##card",ImVec2(cellWidth,actionY));
                    ImGui::SetCursorPos(ImVec2(x,rowY+actionY+actionHeight));
                    clicked=ImGui::InvisibleButton("##card-name",ImVec2(cellWidth,cardHeight-actionY-actionHeight)) || clicked;
                    ImGui::SetCursorPos(ImVec2(x,rowY+actionY));
                    clicked=ImGui::InvisibleButton("##card-left",ImVec2(actionInset,actionHeight)) || clicked;
                    ImGui::SetCursorPos(ImVec2(x+actionInset+actionWidth,rowY+actionY));
                    clicked=ImGui::InvisibleButton("##card-gap",ImVec2(actionGap,actionHeight)) || clicked;
                    ImGui::SetCursorPos(ImVec2(x+cellWidth-actionInset,rowY+actionY));
                    clicked=ImGui::InvisibleButton("##card-right",ImVec2(actionInset,actionHeight)) || clicked;
                }
                ImGui::PopItemFlag();
                if(hovered) {
                    hoveredThisFrame=true;
                    if(!hoveredKey || *hoveredKey!=item.key) {hoveredKey=item.key;hoverSince=std::chrono::steady_clock::now();}
                }

                auto* draw=ImGui::GetWindowDrawList();
                const ImVec2 cardMax(origin.x+cellWidth,origin.y+cardHeight);
                const auto& palette=Palette();
                const float cardRounding=palette.cardRounding*activeScale;
                const float imageRounding=palette.cardImageRounding*activeScale;
                const float badgeRounding=palette.badgeRounding*activeScale;
                const float borderBase=std::max(1.0f,std::round(activeScale));
                draw->AddRectFilled(origin,cardMax,selected?palette.cardSelectedBg:palette.cardBg,cardRounding);
                draw->AddRect(origin,cardMax,selected?palette.cardSelectedBorder:hovered?palette.cardHoveredBorder:palette.cardBorder,cardRounding,0,selected?borderBase*2.0f:borderBase);

                const ImVec2 imageMin(origin.x+borderBase,origin.y+borderBase);
                const ImVec2 imageMax(origin.x+cellWidth-borderBase,origin.y+imageHeight+borderBase);
                draw->AddRectFilled(imageMin,imageMax,palette.cardImageBg,imageRounding);
                CustomizationPreview preview;
                if(previewProvider) preview=previewProvider(item,true);
                else if(index<previewFacts.size()) preview=previewFacts[index];
                // 首次解码或轻量查询碰到try-lock时，按可见项补齐尺寸，下一帧仅重建几何。
                if(preview.width>0 && preview.height>0 && index<layoutPreviews.size()
                    && (layoutPreviews[index].width!=preview.width || layoutPreviews[index].height!=preview.height)) {
                    layoutPreviews[index].width=preview.width;layoutPreviews[index].height=preview.height;layoutWidth=-1;
                }
                ImTextureID texture=preview.texture;
                if(!texture && preview.rgbaOwner && !preview.rgbaOwner->empty() && uploadPreviewPixels) {
                    const unsigned char* pixels=preview.rgbaPixels?preview.rgbaPixels:preview.rgbaOwner->data();
                    texture=uploadPreviewPixels(item.key,pixels,preview.width,preview.height);
                }
                if(texture && preview.width>0 && preview.height>0) {
                    // 模型沿用整张画布；发型与道具按有效透明边界外扩少量内边距显示，等比缩放，不拉伸、不裁掉轮廓。
                    float sourceX=0,sourceY=0,sourceW=static_cast<float>(preview.width),sourceH=static_cast<float>(preview.height);
                    ImVec2 boxMin=imageMin,boxMax=imageMax;
                    if(!models && preview.contentWidth>0 && preview.contentHeight>0) {
                        const float pad=std::max(2.0f,0.04f*std::max(preview.contentWidth,preview.contentHeight));
                        sourceX=std::max(0.0f,preview.contentX-pad);sourceY=std::max(0.0f,preview.contentY-pad);
                        sourceW=std::min(static_cast<float>(preview.width),preview.contentX+preview.contentWidth+pad)-sourceX;
                        sourceH=std::min(static_cast<float>(preview.height),preview.contentY+preview.contentHeight+pad)-sourceY;
                        const float boxPad=UiScaled(6.0f);
                        boxMin={imageMin.x+boxPad,imageMin.y+boxPad};boxMax={imageMax.x-boxPad,imageMax.y-boxPad};
                    }
                    const float boxW=boxMax.x-boxMin.x,boxH=boxMax.y-boxMin.y;
                    float scale=std::min(boxW/sourceW,boxH/sourceH);
                    if(!models) scale=std::min(scale,2.0f*activeScale);
                    const ImVec2 size(sourceW*scale,sourceH*scale);
                    const ImVec2 pos(boxMin.x+(boxW-size.x)*0.5f,boxMin.y+(boxH-size.y)*0.5f);
                    const ImVec2 uv0(sourceX/preview.width,sourceY/preview.height),uv1((sourceX+sourceW)/preview.width,(sourceY+sourceH)/preview.height);
                    draw->PushClipRect(imageMin,imageMax,true);
                    draw->AddImage(texture,pos,ImVec2(pos.x+size.x,pos.y+size.y),uv0,uv1);
                    draw->PopClipRect();
                    if(preview.fallback && previewStyle==2) {
                        const char* badge=Tr(Tx::card_badge_generic);const ImVec2 badgeSize=ImGui::CalcTextSize(badge);
                        draw->AddText(ImVec2(imageMax.x-badgeSize.x-UiScaled(8.0f),imageMax.y-badgeSize.y-UiScaled(6.0f)),palette.cardMutedText,badge);
                    }
                } else {
                    // 资源读取中或确实缺图时显示简短占位，不显示其他种类图片，也不冒充原生 3D 预览。
                    const char* missing=Tr(preview.loading?Tx::card_image_loading:Tx::card_image_missing);
                    const ImVec2 labelSize=ImGui::CalcTextSize(missing);
                    draw->AddText(ImVec2(imageMin.x+(cellWidth-labelSize.x)*0.5f,imageMin.y+imageHeight*0.5f-labelSize.y*0.5f),palette.cardPlaceholderText,missing);
                    if(preview.width>0 && preview.height>0) {
                        const std::string dimensions=std::to_string(preview.width)+" × "+std::to_string(preview.height);
                        const ImVec2 size=ImGui::CalcTextSize(dimensions.c_str());
                        draw->AddText(ImVec2(imageMax.x-size.x-UiScaled(9.0f),imageMax.y-size.y-UiScaled(7.0f)),palette.cardMutedText,dimensions.c_str());
                    }
                }

                const auto recommendation=state.recommendationReasons.find(item.key);
                if(recommendation!=state.recommendationReasons.end() && !recommendation->second.empty()) {
                    auto title=recommendation->second.front();const auto separator=title.find(" [PVID");if(separator!=std::string::npos) title.resize(separator);
                    const auto badge=EllipsizeText(Trf(Tx::card_badge_recommended,{{"title",title}}),cellWidth-UiScaled(24.0f));
                    const float recPad=UiScaled(5.0f),recHeight=std::max(UiScaled(29.0f),ImGui::GetTextLineHeight()+UiScaled(8.0f));
                    draw->AddRectFilled(ImVec2(origin.x+recPad,origin.y+recPad),ImVec2(origin.x+cellWidth-recPad,origin.y+recPad+recHeight),palette.recommendBg,badgeRounding);
                    draw->AddText(ImVec2(origin.x+UiScaled(10.0f),origin.y+recPad+(recHeight-ImGui::GetTextLineHeight())*0.5f),palette.recommendText,badge.c_str());
                }
                if(browseOnly) {
                    const char* badge=Tr(Tx::card_browse_only);const ImVec2 badgeSize=ImGui::CalcTextSize(badge);
                    draw->AddRectFilled(ImVec2(imageMax.x-badgeSize.x-UiScaled(14.0f),imageMin.y+UiScaled(5.0f)),ImVec2(imageMax.x-UiScaled(4.0f),imageMin.y+badgeSize.y+UiScaled(11.0f)),palette.browseBg,badgeRounding);
                    draw->AddText(ImVec2(imageMax.x-badgeSize.x-UiScaled(9.0f),imageMin.y+UiScaled(8.0f)),palette.browseText,badge);
                }
                const float textInset=UiScaled(10.0f),clipLeft=UiScaled(8.0f),clipRight=UiScaled(6.0f),clipPad=UiScaled(2.0f);
                const float textWidth=cellWidth-textInset*2.0f;
                const std::string name=EllipsizeText(item.name,textWidth);
                draw->PushClipRect(ImVec2(origin.x+clipLeft,origin.y+nameOffset-clipPad),ImVec2(origin.x+cellWidth-clipRight,origin.y+detailOffset-clipPad),true);
                draw->AddText(ImVec2(origin.x+textInset,origin.y+nameOffset),ImGui::GetColorU32(ImGuiCol_Text),name.c_str());
                draw->PopClipRect();
                // 卡片只保留名称、必要人物、ID 与一个简短有效来源；道具的部位由子标签表达，不重复显示共通 ALL。
                std::string secondLine;
                if(domain==CustomizationDomain::Accessories) secondLine="ID "+std::to_string(item.key.id);
                else secondLine=std::string(CustomizationCharacterName(DisplayCharacter(domain,item)))+" · ID "+std::to_string(item.key.id);
                if(!models && catalog) secondLine+=" · "+SourceShortLabel(*catalog,item);
                secondLine=EllipsizeText(secondLine,textWidth);
                draw->PushClipRect(ImVec2(origin.x+clipLeft,origin.y+detailOffset-clipPad),ImVec2(origin.x+cellWidth-clipRight,origin.y+cardHeight-clipPad),true);
                draw->AddText(ImVec2(origin.x+textInset,origin.y+detailOffset),ImGui::GetColorU32(SearchSecondaryTextColor()),secondLine.c_str());
                draw->PopClipRect();

                if(clicked) {
                    if(state.cursor.selected!=index && invalidateModuleLocate) invalidateModuleLocate();
                    state.cursor.selected=index;
                    state.cursor.intendedColumn=cell.startColumn;
                    state.scroll=false;
                    cardClicked=true;
                    RequestLocate(item.key,bodyDoubleClick?CustomizationOrigin::CardDoubleClick:CustomizationOrigin::CardSingleClick);
                }
                if(showActions) {
                    const auto capability=actionCapability?actionCapability(item.key):CustomizationActionCapability{};
                    const bool unavailable=SearchPending() || composing || catalogRequiresRestart || capability.busy;
                    ImGui::SetCursorPos(ImVec2(x+actionInset,rowY+actionY));
                    const bool removal=!models && capability.equipped;
                    ImGui::BeginDisabled(unavailable || (removal?!capability.remove:!capability.equip));
                    const Tx equipText=removal?(domain==CustomizationDomain::Hair?Tx::card_match_module:Tx::card_remove)
                        :capability.equipped?Tx::card_equipped:models?Tx::card_equip:Tx::card_change;
                    const bool equip=ThemedPrimaryButton((std::string(Tr(equipText))+"###card-equip").c_str(),ImVec2(actionWidth,actionHeight));
                    ImGui::EndDisabled();
                    const std::string pageHint=Trf(Tx::card_open_page_hint,{{"page",CustomizationDomainPageName(domain)}});
                    // 参数 reason/shortcut 为当前按钮说明和快捷键；悬浮时总是显示快捷键，让用户下次可以直接按。
                    const auto actionTip=[](const std::string& reason,const char* shortcut) {
                        return (reason.empty()?std::string():reason+"\n")+Trf(Tx::card_shortcut,{{"key",shortcut}});
                    };
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",actionTip(!capability.targetPage?pageHint:capability.equipReason,"Ctrl+E").c_str());
                    ImGui::SetCursorPos(ImVec2(x+actionInset+actionGap+actionWidth,rowY+actionY));
                    ImGui::BeginDisabled(unavailable || !capability.preview);
                    const bool previewClicked=ThemedSecondaryButton((std::string(Tr(Tx::card_preview))+"###card-preview").c_str(),ImVec2(actionWidth,actionHeight));
                    ImGui::EndDisabled();
                    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",actionTip(!capability.targetPage?pageHint:capability.previewReason,"Ctrl+P").c_str());
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && inButton) {
                        suppressActionRelease=ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && actionPressKey && *actionPressKey==item.key;
                        actionPressKey=item.key;ResetBodyClick();
                    }
                    const bool duplicate=suppressActionRelease && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
                    if(equip && !duplicate) RequestAction(item.key,removal?CustomizationAction::Remove:CustomizationAction::Equip);
                    if(previewClicked && !duplicate) RequestAction(item.key,CustomizationAction::Preview);
                    if(capability.equipped) draw->AddText(ImVec2(origin.x+cellWidth-UiScaled(13.0f)-ImGui::CalcTextSize(Tr(Tx::card_equipped)).x,origin.y+UiScaled(8.0f)),palette.equippedText,Tr(Tx::card_equipped));
                }
                const bool keyboardFocused=gridNavigation && selected;
                const bool hoverMature=hovered && hoveredKey && *hoveredKey==item.key && std::chrono::steady_clock::now()-hoverSince>=kHoverDelay;
                if((keyboardFocused || hoverMature) && (!detailItem || keyboardFocused)) {detailItem=&item;detailPreview=preview;}
                ImGui::PopID();ImGui::PopID();
            }
            ImGui::SetCursorPosY(rowY+rowHeight);
        }
    }
    const int firstRendered=clipper.DisplayStart,lastRendered=clipper.DisplayEnd;
    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !bodyPressedThisFrame) ResetBodyClick();
    gridScrollY=ImGui::GetScrollY();
    state.scrollY=gridScrollY;
    ImGui::EndChild();
    if(cardClicked) {
        ImGui::SetFocusID(gridFocusId,parent);ImGui::FocusWindow(parent);
        gridNavigation=true;textNavigation=false;
    }
    if(hoveredKey && !hoveredThisFrame) ClearHoveredItem(*this);
    if(hoveredKey && std::chrono::steady_clock::now()-hoverSince>=kHoverDelay && !detailItem) ClearHoveredItem(*this);
    if(detailItem) DrawItemDetails(*this,*detailItem,detailPreview);

    if(previewProvider && !gridRows.empty()) {
        for(int row:{firstRendered-1,lastRendered}) {
            if(row<0 || row>=static_cast<int>(gridRows.size()) || (row>=firstRendered && row<lastRendered)) continue;
            for(size_t cellIndex:gridRows[static_cast<size_t>(row)]) {
                const auto index=gridCells[cellIndex].resultIndex;
                previewProvider(catalog->items[state.results[index]],true);
            }
        }
    }

    SubmitPendingLocate(*this,state);
    ImGui::Separator();
    if(catalog && !state.results.empty()) {
        state.cursor.selected=std::min(state.cursor.selected,state.results.size()-1);
        const auto& selected=catalog->items[state.results[state.cursor.selected]];
        const std::string selectedText=selected.name+" · ID "+std::to_string(selected.key.id);
        const float footerWidth=ImGui::GetContentRegionAvail().x;
        const bool compactFooter=footerWidth>=UiScaled(400.0f);
        // 底栏只做原位定位：不在目标页时禁用并提示双击；发型／道具还需已认证的定位 Profile。
        const auto capability=actionCapability?actionCapability(selected.key):CustomizationActionCapability{};
        const bool targetPage=models?(!actionCapability || capability.targetPage):capability.targetPage;
        const bool certified=models || capability.locate;
        const bool connected=models?bool(submitModuleLocate):bool(submitItemRequest);
        const bool browseOnly=BrowseOnly(selected);
        const bool canSubmit=connected && !catalogRequiresRestart && !SearchPending() && targetPage && certified && !browseOnly;
        const std::string footerLabel=browseOnly?std::string(Tr(Tx::card_browse_only)):!connected && !models?std::string(Tr(Tx::card_footer_unsupported))
            :!targetPage?Trf(Tx::card_footer_open_page,{{"page",CustomizationDomainPageName(domain)}}):!certified?std::string(Tr(Tx::card_footer_unsupported)):std::string(Tr(Tx::card_footer_locate));
        const float buttonWidth=std::max(UiScaled(models?150.0f:190.0f),ImGui::CalcTextSize(footerLabel.c_str()).x+UiScaled(24.0f));
        const std::string footerText=status.empty()?selectedText:status;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(EllipsizeText(footerText,compactFooter?footerWidth-buttonWidth-UiScaled(16.0f):footerWidth).c_str());
        if(ImGui::IsItemHovered() && ImGui::CalcTextSize(footerText.c_str()).x>ImGui::GetItemRectSize().x) {
            ImGui::BeginTooltip();ImGui::PushTextWrapPos(ImGui::GetFontSize()*30);ImGui::TextUnformatted(footerText.c_str());ImGui::PopTextWrapPos();ImGui::EndTooltip();
        }
        if(compactFooter) ImGui::SameLine(footerWidth-buttonWidth+ImGui::GetWindowContentRegionMin().x);
        ImGui::BeginDisabled(!canSubmit);
        // 与搜索框、筛选框同为标准控件高度，左侧状态文字按同一高度对齐。
        if(ThemedPrimaryButton((footerLabel+"###footer-locate").c_str(),ImVec2(buttonWidth,ImGui::GetFrameHeight()))) RequestLocate(selected.key);
        ImGui::EndDisabled();
        if(!canSubmit && !models && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s",!targetPage?Trf(Tx::card_tooltip_open_page,{{"page",CustomizationDomainPageName(domain)}}).c_str():capability.locateReason.c_str());
    } else if(!catalog) {
        ImGui::TextWrapped("%s",status.empty()?Tr(Tx::catalog_loading):status.c_str());
    } else if(SearchPending()) {
        ImGui::TextUnformatted(Tr(Tx::catalog_searching_filters));
    } else if(catalog->items.empty()) {
        ImGui::TextWrapped("%s",Tr(Tx::catalog_no_items));
    } else {
        const std::string empty=Trf(Tx::catalog_no_match,{{"item",DomainNoun(domain)}});
        ImGui::TextWrapped("%s",status.empty()?empty.c_str():status.c_str());
    }
    controlNavigation=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup) || (!textNavigation && !gridNavigation);
    ImGui::PopID();
}
}
