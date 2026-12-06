#pragma once
#include "i18n.h"
#include <cstdint>
#include <string>
namespace diva {
// 歌曲主体双击、难度按钮与键盘分别标记；前两者按用户指令允许跨页，连按两次 Enter 与主体双击共用 BodyDoubleClick。
enum class SongOrigin { Keyboard, BodySingleClick, BodyDoubleClick, DifficultyButton };
struct Request {
    int pvid=0, difficulty=0, style=0; uint64_t serial=0;
    // 稳定歌曲身份、查询和目录代数；不使用结果行号作为跨页目标。
    SongOrigin origin=SongOrigin::Keyboard;
    uint64_t queryRevision=0,catalogGeneration=0,firstClickRevision=0;
    int firstClickPvid=0;
};
struct Snapshot {
    // 实际菜单、过渡标记、请求字段和实际可见 PVID。
    bool supported=false;
    // subCurrent/subNext/subProc 分别是 ModeInfo 的 sub_current、sub_next、sub_proc。
    int subCurrent=-1,subNext=-1,subProc=-1,pvid=-1,difficulty=-1,style=-1,visiblePvid=-1;
    // 实际选曲对象的难度与模式；稳定性由连续观察判定，不把控制标记当布尔值。
    int visibleDifficulty=-1,mode=0;
    bool stable=true;
    // 播放列表添加曲目时的活动歌曲列表；右侧编辑状态不得置位。
    bool playlistSong=false;
    // 原生定位入口写入的列表目标索引与当前歌曲身份一致。
    bool playlistHighlightMatched=false;
};
// 生成中文状态诊断；参数 snapshot 为独立读回的菜单与选曲数据。
std::string DescribeSnapshot(const Snapshot& snapshot);
class Memory {
public:
    // 读取当前真实状态。
    virtual Snapshot Read()=0;
    // 触发菜单阶段；参数 next 为目标 ModeSub。
    virtual bool Transition(int next)=0;
    // 写入选曲字段；参数 request 为已验证请求。
    virtual bool Select(const Request& request)=0;
    // 声明是否支持经过 PC 入口核查的原界面定位。
    virtual bool SupportsDirect() const { return false; }
    // 在当前选曲任务中提交；参数 request 为已验证的歌曲、难度与风格。
    virtual bool DirectSelect(const Request& request) { (void)request;return false; }
    // 跨风格切换前先切到目标难度并重建列表，让 New Classics 刷新可用风格选项；参数 request 为目标。
    virtual bool PrepareStyleSwitch(const Request& request) { (void)request;return false; }
    // 请求在下一游戏帧向 New Classics 注入一次风格切换按键（F7）。
    virtual bool RequestStyleToggle() { return false; }
    // 清理尚未消费的风格切换请求，防止取消或异常退出后误触发。
    virtual void ClearStyleToggle() {}
    // 允许派生适配器安全析构。
    virtual ~Memory()=default;
};
class Selector {
public:
    // 提交有效谱面；参数 request/available/snapshot/now 为请求、可用性、状态和毫秒时钟。
    bool Submit(Request request,bool available,const Snapshot& snapshot,uint64_t now);
    // 每帧推进一次，禁止阻塞；参数 memory/now 为适配器与毫秒时钟。
    void Tick(Memory& memory,uint64_t now);
    // 返回当前请求是否尚未结束。
    bool Busy() const;
    // 取消后续定位与反馈，不反向写回玩家当前歌曲；已完成的原生调用不撤销。
    void Cancel();
    std::string message=Tr(Tx::selector_initial);
    bool succeeded=false;
private:
    enum class Phase { Idle, Begin, SwitchStyle, Prepare, Verify, Recover };
    Phase phase=Phase::Idle;
    Request request;
    Request original;
    std::string failure;
    bool direct=false;
    bool playlist=false;
    uint64_t start=0,phaseTime=0;
    int confirmations=0;
    int styleAttempts=0;
    // 仅在自己进入的已知中间菜单恢复原高亮；参数 memory/snapshot/reason/now 为适配器、状态、原因与时钟。
    void Abort(Memory& memory,const Snapshot& snapshot,const std::string& reason,uint64_t now);
};
}
