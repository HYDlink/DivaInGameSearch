#pragma once
#include "module_locator.h"
#include "selector.h"
#include <functional>
#include <memory>
#include <unordered_map>

namespace diva {
// 页身份来自类型化的外层字段和已核查场景树；未知页不授予导航权限。
enum class NativePage { Unknown, Home, Song, Parent, Module, Hair, Accessory };
struct NativePageSnapshot {
    NativePage page=NativePage::Unknown;
    uintptr_t controller=0,configuration=0,manager=0,head=0,node=0,target=0,scene=0,state=0,song=0;
    int mode=-1,modeProc=-1,subCurrent=-1,subNext=-1,subProc=-1,key=-1,transition=-1;
    int internal=-1,parentCursor=-1,parentPhase=-1,popup=-1,pvid=-1,songState=-1;
    uint8_t modeShift=1,subShift=1;
    int slot=-1,slotCount=-1,nativeScope=-1,sourcePvid=-1;
    // 当前槽位实际装备的模型 ID：优先独立记录，缺失时用临时显示配置；用于解析发型／道具人物。
    int model=-1;
    bool idle=false;
};
// 动态读取 base + 0x14AB9E3 判定是否处于 PS4 Future Tone UI 模式（不在 Init 缓存）。
bool IsFutureToneMode(uintptr_t base);
// 返回最近 250ms 内仍在运行控制帧且未销毁的 PVselPS4 实例指针，否则返回 0。
uintptr_t ActivePvSelPs4();
bool IsPs4PlaylistMode(uintptr_t base);
bool IsPs4SurvivalMode(uintptr_t base);
// 参数 base 为已通过 SHA-256 核验的动态基址；只读当前页面，不扫描驻留对象。
NativePageSnapshot ReadNativePage(uintptr_t base);
// 参数 page 为只读页面快照；返回是否来自播放列表自定义外层状态（Mode::Game、子状态 PlaylistSel／Game）。
// 播放列表来源与普通单曲共用场景与控制器，但独立保存记录位于 controller+0x10；动作事务须绑定该外层子状态。
bool IsPlaylistCustomization(const NativePageSnapshot& page);
// 参数 base 为定位器已核验基址，先核对入口再链式安装三种真实帧边界。
bool InitializeNativePageRouter(uintptr_t base);
// 参数 request/message 为统一稳定目标及即时反馈；跨页权限在此独立核查。
bool SubmitCustomizationRequest(const CustomizationLocateRequest& request,std::string& message);
// 参数 now/generation 为单调时刻及UI目录代数；只推进超时与读回，不执行原生函数。
void TickNativePageRouter(uint64_t now,uint64_t generation);
// 返回路由或服装定位的单条真实状态。
ModuleLocateStatus PollNativePageRouter();
// 立即发布取消代数，已受理的原生退出由游戏自然收尾，不逆向覆盖玩家行为。
void CancelNativePageRouter();
// 参数 key 为具体卡片；读取当前能力，未知范围、槽位与拥有状态保持关闭。
CustomizationActionCapability ReadCustomizationActionCapability(const CustomizationKey& key,CustomizationCharacter targetCharacter=CustomizationCharacter::Unknown);
// 参数 domain 为发型或自定义道具；返回 Profile 能力，并按缓存的当前原生页填写 targetPage，不在目标页时全部关闭。
CustomizationActionCapability ReadCustomizationItemActionCapability(CustomizationDomain domain,std::optional<CustomizationKey> key=std::nullopt);
// 返回缓存的当前空闲原生页（至多100毫秒刷新一次）；过渡中返回 Unknown，仅用于打开面板时选择领域与能力显示。
NativePage CurrentNativePage();
// 最新目录中的目标事实；网关据此重算领域、部位与人物分类，不信任界面传入的目标页。
struct CustomizationTargetFacts {
    CustomizationDomain domain=CustomizationDomain::Models;
    CustomizationPart part=CustomizationPart::Unknown;
    CustomizationCharacter character=CustomizationCharacter::Unknown;
};
// 参数 resolver 接收当前自定义页快照，返回实际歌者槽位所属人物；未知返回空。网关、到达分发与执行器帧共用该结果。
void ConfigureCustomizationSingerResolver(std::function<std::optional<CustomizationCharacter>(const NativePageSnapshot&)> resolver);
// 参数 characters 为模块 ID 到人物的只读快照，用于按当前槽位实际装备的模型解析人物；传空恢复为只看 PV 演出角色。
// 该表由界面线程在目录更新后发布，游戏帧线程只读取，不访问界面对象。
void PublishCustomizationModelCharacters(std::shared_ptr<const std::unordered_map<int,CustomizationCharacter>> characters);
// 返回缓存页面上当前实际歌者的人物、槽位与上下文代数；不在自定义页或无法解析时返回空。只读，不改变游戏状态。
std::optional<CustomizationContext> ReadCustomizationSingerContext();
// 参数 resolver 接收稳定键与目录指纹，返回最新目录事实；指纹不符或目标缺失时返回空。须在帧线程可安全读取的快照上实现。
void ConfigureCustomizationTargetResolver(std::function<std::optional<CustomizationTargetFacts>(const CustomizationKey&,const std::string&)> resolver);
// 歌曲路由进度只描述真实阶段；定位成功仍由原歌曲Selector独立读回。
struct SongNavigationStatus {uint64_t serial=0;bool busy=false,completed=false,succeeded=false;std::string message;};
// 参数submit/cancel为既有歌曲定位器的提交与取消接线，不在原生导航帧直接写选曲。
void ConfigureSongNavigation(std::function<bool(Request,std::string&)> submit,std::function<void()> cancel);
// 参数report接收共享路由Hook自身CPU耗时，不包含被保留的游戏原帧函数。
void ConfigureNativePerformance(std::function<void(double)> report);
// 参数request/available/message为稳定歌曲、谱面与反馈；网关只允许主体双击或难度按钮跨页。
bool SubmitSongNavigation(const Request& request,bool available,std::string& message);
// 参数now/generation/revision为当前时刻与UI身份；到达后才提交既有定位器。
void TickSongNavigation(uint64_t now,uint64_t generation,uint64_t revision);
// 参数success/message为既有Selector独立读回结果，不把页面到达当定位成功。
void CompleteSongNavigation(bool success,const std::string& message);
// 取消后续歌曲路由，已执行的原生退出由游戏完成，不反向跳页。
void CancelSongNavigation();
// 返回歌曲路由及定位交接的实际进度。
SongNavigationStatus PollSongNavigation();
}
