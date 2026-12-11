#include "i18n.h"
#include "game.h"
#include "host.h"
#include "native_memory.h"
#include "native_page_router.h"
#include <detours.h>
#include <Psapi.h>
#include <atomic>
#include <vector>
#include <cstring>

namespace diva {
using namespace native;
using InputFn=void*(__fastcall*)(int);
using ButtonTappedFn=bool(__fastcall*)(void*,int);
static InputFn originalInput=nullptr;
static ButtonTappedFn originalButtonTapped=nullptr;
static std::atomic<bool> pendingStyleToggle{false};
// 在原有输入链之后返回空玩家状态；参数 player 为游戏请求玩家编号。
static void* __fastcall FilterInput(int player) {
    if(App().captures.load(std::memory_order_relaxed)) return originalInput(1);
    return originalInput(player);
}
// 仅在主动切换游戏风格时向 New Classics 注入一次 F7 按键触发；参数 state/key 为输入对象与游戏按键号。
static bool __fastcall FilterButtonTapped(void* state,int key) {
    if(key==kGameStyleToggleKey && pendingStyleToggle.exchange(false,std::memory_order_acq_rel)) return true;
    return originalButtonTapped(state,key);
}
// 安全调用 New Classics 导出的当前风格查询函数；参数 fn 为 GetStateGameStyle 导出地址。
static bool ReadNcGameStyle(int(__cdecl* fn)(),int& outStyle) {
    __try {
        int value=fn();
        if(value>=0 && value<=2) { outStyle=value; return true; }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
// 调用已按 PC 上游与构建核对的列表重建函数；参数 address/object 为入口和实际任务。
static bool CreateNativeList(uintptr_t address,uintptr_t object) {
    __try { return ((bool(__fastcall*)(void*))address)((void*)object); } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// FT UI 的 PVselPS4CreateSortedPVList (0x206C30) 返回 void，严禁按 bool 读取 AL。
static bool CreateNativePs4List(uintptr_t address,uintptr_t object) {
    __try { ((void(__fastcall*)(void*))address)((void*)object); return true; } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// FT UI 设置列表下标后同步刷新 CommonMenu 可见区（0x211D00）。
static bool InitCommonMenuList(uintptr_t address,uintptr_t cmn,uintptr_t list) {
    __try { ((void(__fastcall*)(void*,void*))address)((void*)cmn,(void*)list); return true; } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// 调用原生筛选刷新入口；参数 address/object 为入口和实际任务。
static bool RefreshNativeList(uintptr_t address,uintptr_t object) {
    __try { ((void(__fastcall*)(void*,int))address)((void*)object,0);return true; } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// 让原生列表滚动到目标下标；参数 address/list/index 为入口、列表及已搜索出的下标。
static bool HighlightNativeList(uintptr_t address,uintptr_t list,int index) {
    __try { ((void(__fastcall*)(void*,int,int))address)((void*)list,index,0);return true; } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// 从 PC 实际可见向量查找逻辑 PVID；参数 object/pvid 为真实任务与目标编号。
static int FindNativeIndex(uintptr_t object,int pvid,uintptr_t selPvDataOffset=pv_selector::kSelPvData) {
    uintptr_t vector=0,begin=0,end=0;
    if(!ReadAt(object+selPvDataOffset,vector) || !vector || !ReadAt(vector,begin) || !ReadAt(vector+8,end) || end<begin || (end-begin)%8 || (end-begin)/8>100000) return -1;
    for(size_t i=0;i<(end-begin)/8;++i) {
        uintptr_t pv=0,data=0,entry=0;int id=-1;
        if(ReadAt(begin+i*8,pv) && pv && ReadAt(pv,data) && data && ReadAt(data,entry) && entry && ReadAt(entry,id) && id==pvid) return (int)i;
    }
    return -1;
}
// 调用已核对 PC 入口的只读选曲对象获取器；参数 address 为无参获取函数。
static uintptr_t ReadSelectorObject(uintptr_t address) {
    __try { return ((uintptr_t(__fastcall*)())address)(); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// 取得本进程适配器。
GameMemory& Game() { static GameMemory* memory=new GameMemory; return *memory; }
// 核查本机已记录构建，安装链式输入 Hook，并解析 New Classics 风格地址。
void GameMemory::Initialize() {
    supported=false;inputReady=false; base=(uintptr_t)GetModuleHandleW(nullptr);
    wchar_t path[32768]{}; GetModuleFileNameW(nullptr,path,32768);
    if(fs::path(path).filename()!=L"DivaMegaMix.exe") { inputReady=true;diagnostic="当前是验证宿主，已禁用游戏内存访问。"; return; }
    IMAGE_DOS_HEADER dos{}; IMAGE_NT_HEADERS64 nt{};
    if(!ReadAt(base,dos) || !ReadAt(base+dos.e_lfanew,nt) || !IsVerifiedBuild(nt)) {
        diagnostic=Tr(Tx::game_build_unknown); return;
    }
    // 允许前一 Mod 已安装 detour：核对固定入口之后未被补丁覆盖的原函数尾部。
    const unsigned char signature[]={0x4C,0x8B,0x05,0,0,0,0,0x4D,0x85,0xC0,0x74,0x35,0x4C,0x63,0xC9,0x48,0xB8,0,0,0,0,0,0,0,0,0x49,0x8B,0x48,0x08,0x49,0x2B,0x08,0x48,0xF7,0xE9};
    // 本机既有歌词诊断确认入口为 0x1402AC970，参考源码的预设 0x1402AC960 不能直接照搬。
    auto entry=base+rva::kGetInputState;
    unsigned char tail[sizeof(signature)]{};
    SIZE_T read=0;
    if(!ReadProcessMemory(GetCurrentProcess(),(void*)entry,tail,sizeof(tail),&read) || read!=sizeof(tail) || memcmp(tail+25,signature+25,10)!=0) {
        diagnostic=Tr(Tx::game_input_signature); return;
    }
    originalInput=(InputFn)entry;
    DetourTransactionBegin(); DetourUpdateThread(GetCurrentThread());
    auto attach=DetourAttach((PVOID*)&originalInput,FilterInput);
    auto commit=DetourTransactionCommit();
    if(attach!=NO_ERROR || commit!=NO_ERROR) { originalInput=nullptr; diagnostic=Tr(Tx::game_input_failed); return; }
    inputReady=true;
    int pvid=0;
    if(!ReadAt(base+rva::kLastSelectPvId,pvid)) { diagnostic=Tr(Tx::game_song_unreadable); return; }
    // Eden 的数据偏移仅在该构建原槽为零、偏移槽确实含有效 PVID 时启用。
    if(pvid==0) {
        int candidate=0;
        if(ReadAt(base+rva::kLastSelectPvId+kEdenDataOffset,candidate) && candidate>0 && candidate<10000000) dataOffset=kEdenDataOffset;
    }
    ncGetGameStyle=nullptr; buttonTappedReady=false; pendingStyleToggle.store(false,std::memory_order_relaxed);
    ResolveNcStyleApi();
    // 链式安装按键触发 Hook，用于跨风格定位时触发 New Classics 原生风格切换；失败不影响街机定位。
    const uintptr_t tappedEntry=base+rva::kInputIsButtonTapped;
    MEMORY_BASIC_INFORMATION tappedPage{};
    if(VirtualQuery((void*)tappedEntry,&tappedPage,sizeof(tappedPage)) && tappedPage.State==MEM_COMMIT
        && (tappedPage.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) {
        originalButtonTapped=(ButtonTappedFn)tappedEntry;
        DetourTransactionBegin(); DetourUpdateThread(GetCurrentThread());
        auto tappedAttach=DetourAttach((PVOID*)&originalButtonTapped,FilterButtonTapped);
        auto tappedCommit=DetourTransactionCommit();
        if(tappedAttach==NO_ERROR && tappedCommit==NO_ERROR) buttonTappedReady=true;
        else originalButtonTapped=nullptr;
    }
    // 复用歌词项目已在本机使用的 applySel 相对调用，避免沿用其他构建的字段偏移指令地址。
    auto apply=base+rva::kPvSelectorApplySel;unsigned char prefix[19]{};unsigned char opcode=0;int callOffset=0;
    SIZE_T prefixRead=0;
    if(!ReadProcessMemory(GetCurrentProcess(),(void*)apply,prefix,sizeof(prefix),&prefixRead) || prefixRead!=sizeof(prefix)
        || memcmp(prefix,"\x40\x57\x48\x81\xEC",5)!=0 || memcmp(prefix+16,"\x48\x8B\xF9",3)!=0
        || !ReadAt(apply+0x1D0,opcode) || opcode!=0xE8 || !ReadAt(apply+0x1D1,callOffset)) {
        diagnostic=Tr(Tx::game_getter_signature);return;
    }
    selectorGetter=apply+0x1D5+callOffset;
    MEMORY_BASIC_INFORMATION getterPage{};
    if(selectorGetter<base || selectorGetter>=base+nt.OptionalHeader.SizeOfImage || !VirtualQuery((void*)selectorGetter,&getterPage,sizeof(getterPage))
        || !(getterPage.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) { diagnostic=Tr(Tx::game_getter_page);return; }
    selectorObject=ReadSelectorObject(selectorGetter);
    supported=true;
    diagnostic=IsFutureToneUi()
        ?"已核对本机 PC 构建并检测到 PS4 FT UI 模式，支持选曲直接定位、自定义页内搜索及跨页路由。"
        :"已核对本机 PC 构建、输入隔离和实际选曲对象，支持普通歌曲选择界面。";
}
bool GameMemory::IsFutureToneUi() const {
    return supported && IsFutureToneMode(base);
}
// 参数image/output为通过构建校验的主程序基址和固定32字节输出，调用与DML相同的只读语言目录获取器。
static bool ReadLanguageDirectory(uintptr_t image,char* output) {
    __try {
        const unsigned char expected[]={0xE8,0xF6,0xF4,0x08,0x00};
        if(std::memcmp(reinterpret_cast<const void*>(image+rva::kGetLanguageDirectoryCall),expected,sizeof(expected))) return false;
        const char* directory=reinterpret_cast<const char*(__fastcall*)()>(image+rva::kGetLanguageDirectory)();
        if(!directory) return false;
        for(size_t n=0;n<32;++n) {output[n]=directory[n];if(!output[n]) return true;}
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
    return false;
}
// 原生目录形如lang2/cn；限定现有游戏语言集合，未知值返回空。
std::string GameMemory::CurrentLanguage() const {
    char directory[32]{};if(!supported || !base || !ReadLanguageDirectory(base,directory)) return {};
    const std::string path(directory);const auto slash=path.find_last_of('/');if(slash==std::string::npos) return {};
    const auto language=path.substr(slash+1);
    for(const auto* valid:{"jp","en","cn","tw","kr","fr","ge","it","sp"}) if(language==valid) return language;
    return {};
}
// 只读复用直接定位的页面身份守卫，避免把仍驻留的选曲对象误作当前选曲页。
bool GameMemory::IsSongSearchPage() {
    const auto snapshot=Read();uintptr_t object=0;int state=-1,pvid=-1;
    if(snapshot.playlistSong) return true;
    if(IsFutureToneUi()) {
        int s68=-1;
        object=ActivePvSelPs4();
        return snapshot.supported && object && !IsPs4SurvivalMode(base) && snapshot.visiblePvid>0
            && ReadAt(object+pv_sel_ps4::kConfirmState,s68) && s68!=pv_sel_ps4::kConfirmSetup && s68!=pv_sel_ps4::kConfirmWindow
            && ReadAt(object+pv_sel_ps4::kState,state) && state==pv_sel_ps4::kStateIdle
            && ReadAt(object+pv_sel_ps4::kPvId,pvid) && (pvid==snapshot.visiblePvid || pvid==-2);
    }
    return snapshot.supported && snapshot.subCurrent==ModeSub::PvSel && snapshot.subNext==ModeSub::PlaylistSel && snapshot.subProc==ModeProc::Ctrl
        && (snapshot.mode==0 || snapshot.mode==1) && snapshot.visiblePvid>0
        && ReadAt(base+rva::kPvSelectorSwitch,object) && object && ReadAt(object+pv_selector::kState,state) && state==pv_selector::kStateIdle
        && ReadAt(object+pv_selector::kPvId,pvid) && pvid==snapshot.visiblePvid;
}
// 惰性解析 NewClassics.dll 公开导出的当前风格查询函数，兼容任意 Mod 加载顺序。
bool GameMemory::ResolveNcStyleApi() {
    if(ncGetGameStyle) return true;
    HMODULE nc=GetModuleHandleW(L"NewClassics.dll");
    if(!nc) return false;
    ncGetGameStyle=reinterpret_cast<NcGetGameStyleFn>(GetProcAddress(nc,"GetStateGameStyle"));
    return ncGetGameStyle!=nullptr;
}
// 获取独立字段和真实选曲对象中的 PVID。
Snapshot GameMemory::Read() {
    Snapshot s; if(!supported) return s;
    s.supported=true;
    bool ok=ReadAt(base+mode_info::kSubCurrent,s.subCurrent) && ReadAt(base+mode_info::kSubNext,s.subNext) && ReadAt(base+mode_info::kSubProc,s.subProc)
        && ReadAt(base+rva::kLastSelectPvId+dataOffset,s.pvid) && ReadAt(base+rva::kLastSelectDifficulty+dataOffset,s.difficulty);
    s.style=0;
    if(ResolveNcStyleApi()) {
        int ncStyle=0;
        if(ReadNcGameStyle(ncGetGameStyle,ncStyle)) s.style=ncStyle;
    }
    if(IsFutureToneUi()) {
        // FT UI 下绝不读取 kPvSelectorSwitch（ps4.dll 伪造空缓冲区），改读 PVselPS4Ctrl 捕获的真实实例。
        const uintptr_t ps4Object=ActivePvSelPs4();
        s.visiblePvid=-1;s.visibleDifficulty=-1;s.mode=-1;
        if(ps4Object && !IsPs4SurvivalMode(base)) {
            int pvId=-1,diff=-1,edition=-1,menuState=-1;
            if(ReadAt(ps4Object+pv_sel_ps4::kPvId,pvId)) {
                if(pvId==-2) {
                    uintptr_t data2=0,entry=0;int randId=-1;
                    if(ReadAt(ps4Object+pv_sel_ps4::kRandomPv,data2) && data2
                        && ReadAt(data2,entry) && entry && ReadAt(entry,randId) && randId>0 && randId<10000000) pvId=randId;
                }
                if(pvId>0 && pvId<10000000) s.visiblePvid=pvId;
            }
            if(ReadAt(ps4Object+pv_sel_ps4::kDifficulty,diff) && ReadAt(ps4Object+pv_sel_ps4::kEdition,edition)
                && diff>=0 && diff<=PvDifficulty::Extreme && edition>=0 && edition<=PvEdition::Extra) {
                s.visibleDifficulty=edition?kRequestExtraExtreme:diff;
                s.mode=0;
            }
            const int foundIdx=s.visiblePvid>0?FindNativeIndex(ps4Object,s.visiblePvid,pv_sel_ps4::kSelPvData):-1;
            s.playlistSong=IsPs4PlaylistMode(base) && s.visiblePvid>0
                && ReadAt(ps4Object+pv_sel_ps4::kState,menuState) && menuState==pv_sel_ps4::kStateIdle && foundIdx>=0;
            int nativeTarget=-1;
            s.playlistHighlightMatched=s.playlistSong && ReadAt(ps4Object+pv_sel_ps4::kSelTargetIndex,nativeTarget) && nativeTarget==foundIdx;
        }
    } else {
        if(!selectorObject && selectorGetter) selectorObject=ReadSelectorObject(selectorGetter);
        int actualDiff=-1,actualExtra=-1;uint64_t mode=0;
        if(selectorObject && ReadAt(selectorObject,s.visibleDifficulty) && ReadAt(selectorObject+4,actualExtra)
            && ReadAt(selectorObject+0x18,mode)) {
            actualDiff=s.visibleDifficulty;s.visibleDifficulty=actualExtra?kRequestExtraExtreme:actualDiff;s.mode=(int)mode;
            if(actualDiff<0 || actualDiff>PvDifficulty::Extreme || actualExtra<0 || actualExtra>PvEdition::Extra) s.visibleDifficulty=-1;
        } else { s.visiblePvid=-1;s.visibleDifficulty=-1;s.mode=-1; }
        // 01:26:58 高亮爱言叶读到 48，01:29:24 切困难后仍为 48；演奏对象 PVID 在选曲中是 -1，不能复用。
        uintptr_t menuObject=0;int member=0;
        if(ReadAt(base+rva::kPvSelectorSwitch,menuObject) && menuObject && ReadAt(base+rva::kVisiblePvidMember,member) && member>=pv_selector::kVisiblePvidBias && member<=pv_selector::kVisiblePvidMemberMax) {
            if(!ReadAt(menuObject+(intptr_t)member-pv_selector::kVisiblePvidBias,s.visiblePvid) || s.visiblePvid<=0 || s.visiblePvid>=10000000) s.visiblePvid=-1;
        }
        int menuState=-1,taskPvid=-1;
        s.playlistSong=s.subCurrent==ModeSub::PlaylistSel && s.subNext==ModeSub::Game && s.subProc==ModeProc::Ctrl && menuObject && s.visiblePvid>0
            && ReadAt(menuObject+pv_selector::kState,menuState) && menuState==pv_selector::kStateIdle && ReadAt(menuObject+pv_selector::kPvId,taskPvid)
            && taskPvid==s.visiblePvid && FindNativeIndex(menuObject,taskPvid)>=0;
        int nativeTarget=-1;
        s.playlistHighlightMatched=s.playlistSong && ReadAt(menuObject+pv_selector::kSelTargetIndex,nativeTarget)
            && nativeTarget==FindNativeIndex(menuObject,taskPvid);
    }
    s.supported=ok && s.subCurrent>=0 && s.subCurrent<=64 && s.subNext>=0 && s.subNext<=64 && s.style>=0 && s.style<=2;
    auto now=GetTickCount64();
    bool unchanged=s.subCurrent==previous.subCurrent && s.subNext==previous.subNext && s.subProc==previous.subProc
        && s.visiblePvid==previous.visiblePvid && s.visibleDifficulty==previous.visibleDifficulty && s.style==previous.style && s.mode==previous.mode && s.playlistSong==previous.playlistSong;
    if(!unchanged || !stableSince) stableSince=now;
    s.stable=s.supported && unchanged && now-stableSince>=150;
    previous=s;
    return s;
}
// 按已验证菜单协议请求离开当前子状态；参数 next 为 ModeSub::PvSel 或 ModeSub::PlaylistSel。
bool GameMemory::Transition(int next) {
    if(IsFutureToneUi()) { diagnostic="PS4 FT UI 仅使用原位直接定位，不触发 NSW 外层切菜单回退。"; return false; }
    if(!supported || (next!=ModeSub::PvSel && next!=ModeSub::PlaylistSel)) return false;
    auto snapshot=Read(); if(!snapshot.supported || (snapshot.subCurrent!=ModeSub::PvSel && snapshot.subCurrent!=ModeSub::PlaylistSel)) return false;
    return WriteAt(base+mode_info::kSubNext,next) && WriteAt(base+mode_info::kSubProc,ModeProc::Dest);
}
// 按协议写入难度、PVID、风格和全曲筛选；参数 request 为已验证动作。
bool GameMemory::Select(const Request& request) {
    // FT UI 与 NSW 共享 kLastSelect* 全局槽位，允许同步写入。
    if(!supported || (request.style!=0 && !ResolveNcStyleApi())) return false;
    auto s=Read(); if(!s.supported || (s.subCurrent!=ModeSub::PvSel && s.subCurrent!=ModeSub::PlaylistSel)) return false;
    return WriteAt(base+rva::kLastSelectDifficulty+dataOffset,request.difficulty) && WriteAt(base+rva::kLastSelectPvId+dataOffset,request.pvid)
        && WriteAt(base+rva::kLastSelectSortMode+dataOffset,1) && WriteAt(base+rva::kLastSelectSortIndex+dataOffset,pv_selector::kAllSongsSortIndex[1]);
}
// 只要此构建通过启动核查，就坚持原界面路径；失败不会自动把用户送到播放列表。
bool GameMemory::SupportsDirect() const { return true; }
// 跨风格切换前先切到目标难度并重建列表，让 New Classics 刷新该难度的可用风格选项；参数 request 为目标。
bool GameMemory::PrepareStyleSwitch(const Request& request) {
    if(IsFutureToneUi()) {
        if(!supported || !buttonTappedReady || !ResolveNcStyleApi() || request.pvid<=0 || request.difficulty<0 || request.difficulty>kRequestExtraExtreme || request.style<0 || request.style>2) return false;
        auto snapshot=Read();uintptr_t object=ActivePvSelPs4();int s68=-1,internalState=-1,mode=-1,diff=-1,edition=-1,pvid=-1;
        if(!snapshot.supported || snapshot.playlistSong || IsPs4SurvivalMode(base) || IsPs4PlaylistMode(base) || !object
            || !ReadAt(object+pv_sel_ps4::kConfirmState,s68) || s68==pv_sel_ps4::kConfirmSetup || s68==pv_sel_ps4::kConfirmWindow
            || !ReadAt(object+pv_sel_ps4::kState,internalState) || internalState!=pv_sel_ps4::kStateIdle
            || !ReadAt(object+pv_sel_ps4::kSortMode,mode) || mode<0 || mode>3
            || !ReadAt(object+pv_sel_ps4::kDifficulty,diff) || diff<0 || diff>PvDifficulty::Extreme
            || !ReadAt(object+pv_sel_ps4::kEdition,edition) || edition<0 || edition>PvEdition::Extra
            || !ReadAt(object+pv_sel_ps4::kPvId,pvid) || (pvid!=snapshot.visiblePvid && pvid!=-2)) return false;
        const uintptr_t createFn=base+rva::kPvSelPs4CreateSortedPvList;
        if(!IsExecutable(createFn)) return false;
        const int targetDiff=request.difficulty==kRequestExtraExtreme?PvDifficulty::Extreme:request.difficulty;
        const int targetEdition=request.difficulty==kRequestExtraExtreme?PvEdition::Extra:PvEdition::Original;
        const int all=pv_sel_ps4::kAllSongsSortIndex[mode];
        const uintptr_t currentVector=object+pv_sel_ps4::kSortedPvLists+(8*mode+2*targetDiff+targetEdition)*pv_sel_ps4::kSortedPvListStride;
        uintptr_t begin=0,end=0;
        if(!ReadAt(currentVector,begin) || !ReadAt(currentVector+8,end) || end<begin || (end-begin)%pv_sel_ps4::kPvDataSize || (end-begin)/pv_sel_ps4::kPvDataSize>100000) return false;
        if(!WriteAt(object+pv_sel_ps4::kDifficulty,targetDiff) || !WriteAt(object+pv_sel_ps4::kEdition,targetEdition)
            || !WriteAt(object+pv_sel_ps4::kCurPvList,currentVector) || !WriteAt(object+pv_sel_ps4::kSortIndices+mode*4,all)
            || !WriteAt(object+pv_sel_ps4::kCurSortIndex,object+pv_sel_ps4::kSortIndices+mode*4) || !WriteAt(object+pv_sel_ps4::kSortChangeDir,1)) return false;
        return CreateNativePs4List(createFn,object);
    }
    if(!supported || !buttonTappedReady || !ResolveNcStyleApi() || request.pvid<=0 || request.difficulty<0 || request.difficulty>kRequestExtraExtreme || request.style<0 || request.style>2) return false;
    auto snapshot=Read();uintptr_t object=0;int internalState=-1,mode=-1,diff=-1,edition=-1,pvid=-1;
    if(!snapshot.supported || snapshot.playlistSong || snapshot.subCurrent!=ModeSub::PvSel || snapshot.subNext!=ModeSub::PlaylistSel || snapshot.subProc!=ModeProc::Ctrl
        || !ReadAt(base+rva::kPvSelectorSwitch,object) || !object || !ReadAt(object+pv_selector::kState,internalState) || internalState!=pv_selector::kStateIdle
        || !ReadAt(object+pv_selector::kSortMode,mode) || mode<0 || mode>3
        || !ReadAt(object+pv_selector::kDifficulty,diff) || diff<0 || diff>PvDifficulty::Extreme
        || !ReadAt(object+pv_selector::kEdition,edition) || edition<0 || edition>PvEdition::Extra
        || !ReadAt(object+pv_selector::kPvId,pvid) || pvid!=snapshot.visiblePvid) return false;
    const uintptr_t createFn=base+rva::kCreateSortedPvList;
    MEMORY_BASIC_INFORMATION info{};
    if(!VirtualQuery((void*)createFn,&info,sizeof(info)) || info.State!=MEM_COMMIT || !(info.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) return false;
    int targetDiff=request.difficulty==kRequestExtraExtreme?PvDifficulty::Extreme:request.difficulty,targetEdition=request.difficulty==kRequestExtraExtreme?PvEdition::Extra:PvEdition::Original;
    const int all=pv_selector::kAllSongsSortIndex[mode];
    uintptr_t currentVector=object+pv_selector::kSortedPvLists+(8*mode+2*targetDiff+targetEdition)*pv_selector::kSortedPvListStride;
    uintptr_t begin=0,end=0;
    if(!ReadAt(currentVector,begin) || !ReadAt(currentVector+8,end) || end<begin || (end-begin)%pv_selector::kPvDataSize || (end-begin)/pv_selector::kPvDataSize>100000) return false;
    if(!WriteAt(object+pv_selector::kDifficulty,targetDiff) || !WriteAt(object+pv_selector::kEdition,targetEdition)
        || !WriteAt(object+pv_selector::kCurPvList,currentVector) || !WriteAt(object+pv_selector::kSortIndices+mode*4,all)
        || !WriteAt(object+pv_selector::kCurSortIndex,object+pv_selector::kSortIndices+mode*4) || !WriteAt(object+pv_selector::kSortChangeDir,1)) return false;
    return CreateNativeList(createFn,object);
}
// 请求在下一游戏帧向 New Classics 注入一次风格切换按键（F7）。
bool GameMemory::RequestStyleToggle() {
    if(!supported || !buttonTappedReady || !ResolveNcStyleApi()) return false;
    pendingStyleToggle.store(true,std::memory_order_release);
    return true;
}
// 清理尚未消费的风格切换按键请求。
void GameMemory::ClearStyleToggle() {
    pendingStyleToggle.store(false,std::memory_order_release);
}
// 按 Switch QuickJump 的调用语义配合 PC New Classics 的真实入口，原位重建与高亮；参数 request 为目标。
bool GameMemory::DirectSelect(const Request& request) {
    if(IsFutureToneUi()) {
        if(!supported || request.pvid<=0 || request.difficulty<0 || request.difficulty>kRequestExtraExtreme || request.style<0 || request.style>2) return false;
        auto snapshot=Read();uintptr_t object=ActivePvSelPs4();int s68=-1,internalState=-1,mode=-1,diff=-1,edition=-1,pvid=-1;
        const uintptr_t functions[]={base+rva::kPvSelPs4CreateSortedPvList,base+rva::kPvSelPs4ChangeSortFilter,base+rva::kPvListSetSelectedIndex,base+rva::kPvSelPs4InitCommonMenu};
        for(auto function:functions) { if(!IsExecutable(function)) return false; }
        if(snapshot.playlistSong) {
            if(!snapshot.stable || !object) return false;
            int index=FindNativeIndex(object,request.pvid,pv_sel_ps4::kSelPvData);
            if(index<0) {
                int sort=-1;if(!ReadAt(object+pv_sel_ps4::kSortMode,sort) || sort!=0) return false;
                const uintptr_t folder=object+pv_sel_ps4::kSortIndices;
                if(!WriteAt(folder,pv_sel_ps4::kAllSongsSortIndex[0]) || !WriteAt(object+pv_sel_ps4::kCurSortIndex,folder) || !WriteAt(object+pv_sel_ps4::kSortChangeDir,1)
                    || !RefreshNativeList(functions[1],object)) return false;
                index=FindNativeIndex(object,request.pvid,pv_sel_ps4::kSelPvData);
            }
            if(index<0 || !WriteAt(object+pv_sel_ps4::kPvId,request.pvid)) return false;
            if(!RefreshNativeList(functions[1],object)) return false;
            index=FindNativeIndex(object,request.pvid,pv_sel_ps4::kSelPvData);
            return index>=0 && HighlightNativeList(functions[2],object+pv_sel_ps4::kSelPvList,index)
                && InitCommonMenuList(functions[3],object+pv_sel_ps4::kCommonMenu,object+pv_sel_ps4::kSelPvList);
        }
        if(!snapshot.supported || IsPs4SurvivalMode(base) || IsPs4PlaylistMode(base) || !object
            || !ReadAt(object+pv_sel_ps4::kConfirmState,s68) || s68==pv_sel_ps4::kConfirmSetup || s68==pv_sel_ps4::kConfirmWindow
            || !ReadAt(object+pv_sel_ps4::kState,internalState) || internalState!=pv_sel_ps4::kStateIdle
            || !ReadAt(object+pv_sel_ps4::kSortMode,mode) || mode<0 || mode>3
            || !ReadAt(object+pv_sel_ps4::kDifficulty,diff) || diff<0 || diff>PvDifficulty::Extreme
            || !ReadAt(object+pv_sel_ps4::kEdition,edition) || edition<0 || edition>PvEdition::Extra
            || !ReadAt(object+pv_sel_ps4::kPvId,pvid) || (pvid!=snapshot.visiblePvid && pvid!=-2)) { diagnostic="PS4 FT UI 原生选曲对象未通过一致性检查。";return false; }
        if(request.style!=0 && (!ResolveNcStyleApi() || snapshot.style!=request.style)) { diagnostic="当前游戏风格尚未切换到目标风格或未检测到 New Classics。";return false; }
        if(request.style==0 && ResolveNcStyleApi() && snapshot.style!=0) { diagnostic="当前游戏风格尚未切回街机风格。";return false; }
        const int targetDiff=request.difficulty==kRequestExtraExtreme?PvDifficulty::Extreme:request.difficulty;
        const int targetEdition=request.difficulty==kRequestExtraExtreme?PvEdition::Extra:PvEdition::Original;
        const int all=pv_sel_ps4::kAllSongsSortIndex[mode];
        const uintptr_t currentVector=object+pv_sel_ps4::kSortedPvLists+(8*mode+2*targetDiff+targetEdition)*pv_sel_ps4::kSortedPvListStride;
        uintptr_t begin=0,end=0;
        if(!ReadAt(currentVector,begin) || !ReadAt(currentVector+8,end) || end<begin || (end-begin)%pv_sel_ps4::kPvDataSize || (end-begin)/pv_sel_ps4::kPvDataSize>100000) return false;
        if(!WriteAt(object+pv_sel_ps4::kDifficulty,targetDiff) || !WriteAt(object+pv_sel_ps4::kEdition,targetEdition)
            || !WriteAt(object+pv_sel_ps4::kCurPvList,currentVector) || !WriteAt(object+pv_sel_ps4::kSortIndices+mode*4,all)
            || !WriteAt(object+pv_sel_ps4::kCurSortIndex,object+pv_sel_ps4::kSortIndices+mode*4) || !WriteAt(object+pv_sel_ps4::kSortChangeDir,1)) return false;
        if(!CreateNativePs4List(functions[0],object)) { diagnostic="PS4 FT UI 原生歌曲列表重建失败。";return false; }
        int index=FindNativeIndex(object,request.pvid,pv_sel_ps4::kSelPvData);
        if(index<0) { diagnostic="目标歌曲不在该风格与难度的实际生效列表中。";return false; }
        if(!WriteAt(object+pv_sel_ps4::kPvId,request.pvid) || !WriteAt(base+rva::kLastSelectDifficulty+dataOffset,request.difficulty)
            || !WriteAt(base+rva::kLastSelectPvId+dataOffset,request.pvid) || !WriteAt(base+rva::kLastSelectSortMode+dataOffset,mode)
            || !WriteAt(base+rva::kLastSelectSortIndex+dataOffset,all)) return false;
        if(!RefreshNativeList(functions[1],object)) return false;
        index=FindNativeIndex(object,request.pvid,pv_sel_ps4::kSelPvData);
        if(index<0 || !HighlightNativeList(functions[2],object+pv_sel_ps4::kSelPvList,index)
            || !InitCommonMenuList(functions[3],object+pv_sel_ps4::kCommonMenu,object+pv_sel_ps4::kSelPvList)) return false;
        diagnostic="已调用 PS4 FT UI 原生列表重建、筛选刷新与高亮入口，没有请求切换顶层菜单。";return true;
    }
    if(!supported || request.pvid<=0 || request.difficulty<0 || request.difficulty>kRequestExtraExtreme || request.style<0 || request.style>2) return false;
    auto snapshot=Read();uintptr_t object=0;int internalState=-1,mode=-1,diff=-1,edition=-1,pvid=-1;
    // 播放列表选曲不改变难度、风格和播放列表条目，只在当前生效向量中定位。
    if(snapshot.playlistSong) {
        if(!snapshot.stable || !ReadAt(base+rva::kPvSelectorSwitch,object) || !object) return false;
        int index=FindNativeIndex(object,request.pvid);
        if(index<0) {
            // 仅对实机确认的曲名排序切回全曲，其他排序保持原筛选并拒绝未知目标。
            int sort=-1;if(!ReadAt(object+pv_selector::kSortMode,sort) || sort!=0) return false;
            const uintptr_t folder=object+pv_selector::kSortIndices;
            if(!WriteAt(folder,pv_selector::kAllSongsSortIndex[0]) || !WriteAt(object+pv_selector::kCurSortIndex,folder) || !WriteAt(object+pv_selector::kSortChangeDir,1)
                || !RefreshNativeList(base+rva::kChangeSortFilter,object)) return false;
            index=FindNativeIndex(object,request.pvid);
        }
        if(index<0 || !WriteAt(object+pv_selector::kPvId,request.pvid)) return false;
        if(!RefreshNativeList(base+rva::kChangeSortFilter,object)) return false;
        index=FindNativeIndex(object,request.pvid);
        return index>=0 && HighlightNativeList(base+rva::kPvListSetSelectedIndex,object+pv_selector::kSelPvList,index);
    }
    if(!snapshot.supported || snapshot.subCurrent!=ModeSub::PvSel || snapshot.subNext!=ModeSub::PlaylistSel || snapshot.subProc!=ModeProc::Ctrl || !ReadAt(base+rva::kPvSelectorSwitch,object) || !object
        || !ReadAt(object+pv_selector::kState,internalState) || internalState!=pv_selector::kStateIdle || !ReadAt(object+pv_selector::kSortMode,mode) || mode<0 || mode>3
        || !ReadAt(object+pv_selector::kDifficulty,diff) || diff<0 || diff>PvDifficulty::Extreme || !ReadAt(object+pv_selector::kEdition,edition) || edition<0 || edition>PvEdition::Extra
        || !ReadAt(object+pv_selector::kPvId,pvid) || pvid!=snapshot.visiblePvid) { diagnostic="PC 原生选曲对象未通过一致性检查。";return false; }
    // PC 函数来自公开 New Classics 源码，既有模块的 Detour 链照常保留。
    const uintptr_t functions[]={base+rva::kCreateSortedPvList,base+rva::kChangeSortFilter,base+rva::kPvListSetSelectedIndex};
    for(auto function:functions) {
        MEMORY_BASIC_INFORMATION info{};
        if(!VirtualQuery((void*)function,&info,sizeof(info)) || info.State!=MEM_COMMIT || !(info.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY))) return false;
    }
    if(request.style!=0 && (!ResolveNcStyleApi() || snapshot.style!=request.style)) { diagnostic="当前游戏风格尚未切换到目标风格或未检测到 New Classics。";return false; }
    if(request.style==0 && ResolveNcStyleApi() && snapshot.style!=0) { diagnostic="当前游戏风格尚未切回街机风格。";return false; }
    int targetDiff=request.difficulty==kRequestExtraExtreme?PvDifficulty::Extreme:request.difficulty,targetEdition=request.difficulty==kRequestExtraExtreme?PvEdition::Extra:PvEdition::Original;
    const int all=pv_selector::kAllSongsSortIndex[mode];
    uintptr_t currentVector=object+pv_selector::kSortedPvLists+(8*mode+2*targetDiff+targetEdition)*pv_selector::kSortedPvListStride;
    uintptr_t begin=0,end=0;
    if(!ReadAt(currentVector,begin) || !ReadAt(currentVector+8,end) || end<begin || (end-begin)%pv_selector::kPvDataSize || (end-begin)/pv_selector::kPvDataSize>100000) return false;
    if(!WriteAt(object+pv_selector::kDifficulty,targetDiff) || !WriteAt(object+pv_selector::kEdition,targetEdition)
        || !WriteAt(object+pv_selector::kCurPvList,currentVector) || !WriteAt(object+pv_selector::kSortIndices+mode*4,all)
        || !WriteAt(object+pv_selector::kCurSortIndex,object+pv_selector::kSortIndices+mode*4) || !WriteAt(object+pv_selector::kSortChangeDir,1)) return false;
    if(!CreateNativeList(functions[0],object)) { diagnostic="原生歌曲列表重建失败。";return false; }
    int index=FindNativeIndex(object,request.pvid);
    if(index<0) { diagnostic="目标歌曲不在该风格与难度的实际生效列表中。";return false; }
    if(!WriteAt(object+pv_selector::kPvId,request.pvid) || !WriteAt(base+rva::kLastSelectDifficulty+dataOffset,request.difficulty)
        || !WriteAt(base+rva::kLastSelectPvId+dataOffset,request.pvid) || !WriteAt(base+rva::kLastSelectSortMode+dataOffset,mode)
        || !WriteAt(base+rva::kLastSelectSortIndex+dataOffset,all)) return false;
    if(!RefreshNativeList(functions[1],object)) return false;
    index=FindNativeIndex(object,request.pvid);
    if(index<0 || !HighlightNativeList(functions[2],object+pv_selector::kSelPvList,index)) return false;
    diagnostic="已调用 PC 原生列表重建、筛选刷新与高亮入口，没有请求切换顶层菜单。";return true;
}
// 返回通过现有游戏构建核查的动态基址；不向未支持构建暴露可写内存入口。
uintptr_t GameMemory::ExecutableBase() const { return supported?base:0; }
}
