#pragma once
#include "selector.h"
#include <Windows.h>
#include <cstdint>
namespace diva {
class GameMemory:public Memory {
public:
    // 读取已核查 PC 构建的原生语言目录，返回 cn、en、jp 等语言表代码；未知构建或非法值返回空。
    std::string CurrentLanguage() const;
    // 延迟到 DML PostInit 核查可执行文件与安装输入隔离。
    void Initialize();
    // 读取菜单字段与实际选中歌曲。
    Snapshot Read() override;
    // 写入菜单控制标记；参数 next 为已允许目标状态。
    bool Transition(int next) override;
    // 写入歌曲、难度、风格及原版筛选字段；参数 request 为已验证请求。
    bool Select(const Request& request) override;
    // 当前 PC 构建使用原界面定位，不自动退回切菜单方案。
    bool SupportsDirect() const override;
    // 调用 PC 版原生列表和高亮入口；参数 request 为已验证的定位目标。
    bool DirectSelect(const Request& request) override;
    // 跨风格切换前先切到目标难度并重建列表，让 New Classics 刷新可用风格选项；参数 request 为目标。
    bool PrepareStyleSwitch(const Request& request) override;
    // 请求在下一游戏帧向 New Classics 注入一次风格切换按键（F7）。
    bool RequestStyleToggle() override;
    // 清理尚未消费的风格切换按键请求。
    void ClearStyleToggle() override;
    // 返回已通过 PE 构建核查的动态主程序基址，定位器不得使用固定加载地址。
    uintptr_t ExecutableBase() const;
    // 动态判定当前进程是否启用了 PS4 Future Tone UI（base + 0x14AB9E3）。
    bool IsFutureToneUi() const;
    // 只读核对真实选曲对象与页面状态，用于快捷键默认领域，不触发菜单切换。
    bool IsSongSearchPage();
    bool supported=false;
    // 输入隔离不可用时禁止打开可编辑面板，防止未知版本输入穿透。
    bool inputReady=false;
    std::string diagnostic="等待版本检查。";
private:
    using NcGetGameStyleFn=int(__cdecl*)();
    // 惰性解析 NewClassics.dll 公开导出的当前风格查询函数。
    bool ResolveNcStyleApi();
    uintptr_t base=0, dataOffset=0;
    uintptr_t selectorGetter=0,selectorObject=0;
    Snapshot previous;
    uint64_t stableSince=0;
    NcGetGameStyleFn ncGetGameStyle=nullptr;
    bool buttonTappedReady=false;
};
// 获取延迟初始化的游戏适配器。
GameMemory& Game();
}
