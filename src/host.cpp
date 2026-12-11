#include "host.h"
#include "ui_theme.h"
#include <imgui.h>
#include <imgui_impl_win32.h>
#include <imgui_impl_dx11.h>
#include <imm.h>
#include <algorithm>
#include <limits>
#pragma comment(lib,"imm32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace diva {
namespace {
constexpr size_t kPreviewCacheImages=48;
constexpr size_t kPreviewCacheBytes=64u*1024u*1024u;
constexpr int kPreviewMaximumDimension=8192;
}
// 上下文作用域在回调完成后恢复其他 Mod 的上下文。
struct ContextScope {
    ImGuiContext* previous;
    // 参数 context 为本 Mod 上下文。
    explicit ContextScope(void* context):previous(ImGui::GetCurrentContext()) { ImGui::SetCurrentContext((ImGuiContext*)context); }
    // 恢复回调进入前的上下文。
    ~ContextScope() { ImGui::SetCurrentContext(previous); }
};
// 只在加载器已离开装载锁后创建宿主。
Host& App() { static Host* host=new Host; return *host; }
// 参数 key 为 Win32 虚拟键；仅查看当前物理状态，不使用全局竞争的低位事件标记。
static bool PhysicalKeyDown(int key) { return (GetAsyncKeyState(key)&0x8000)!=0; }
// 只记录输入隔离摘要，不写入查询内容或逐键记录。
std::string Host::DescribeInputState() const {
    return "面板="+std::to_string(view.open)+"，隔离="+std::to_string(captures.load())
        +"，待释放键="+std::to_string(std::count(swallowed.begin(),swallowed.end(),true))
        +"，待释放鼠标="+std::to_string(std::count(swallowedMouse.begin(),swallowedMouse.end(),true))
        +"，IME="+std::to_string(view.composing)+"/"+std::to_string(view.imeGuard)
        +"，释放保护="+std::to_string(GetTickCount64()<releaseUntil);
}
// 参数 reason 为调用点给出的清理原因；不修改其他 Mod 的窗口或原生输入链。
void Host::ResetInputState(const char* reason) {
    view.ResetSongBodyClick();if(view.invalidateSongNavigation) view.invalidateSongNavigation();
    view.customization.ResetBodyClick();
    bool hadState=view.open || captures || releaseUntil || std::any_of(swallowed.begin(),swallowed.end(),[](bool value){ return value; })
        || std::any_of(swallowedMouse.begin(),swallowedMouse.end(),[](bool value){ return value; });
    view.open=false; view.composing=false; view.imeGuard=false;
    if(view.customization.invalidateModuleLocate) view.customization.invalidateModuleLocate();
    view.ClearActions(); view.listNavigation=true; view.horizontalNavigation=view.mode==SearchMode::Songs;
    releaseUntil=0; swallowed.fill(false); swallowedMouse.fill(false); captures=false;
    releasedKeys.fill(false); releasedMouse.fill(false);
    if(context) { ContextScope scope(context); ImGui::GetIO().ClearInputKeys(); }
    if(hadState && diagnostic) diagnostic(std::string("输入状态清理：")+reason+"；"+DescribeInputState());
}
// 输入法可能没有接管 Enter，也可能没有发送结束组词消息；查询在组词期间暂停，不能一直等待。
void Host::FinishComposition(HWND hwnd) {
    HIMC ime=ImmGetContext(hwnd);
    const LONG length=ime?ImmGetCompositionStringW(ime,GCS_COMPSTR,nullptr,0):0;
    if(length>0) ImmNotifyIME(ime,NI_COMPOSITIONSTR,CPS_COMPLETE,0);
    else view.composing=false;
    if(ime) ImmReleaseContext(hwnd,ime);
    if(diagnostic) diagnostic("输入法 Enter 兜底：组合串字节="+std::to_string(length)+"，组词="+std::to_string(view.composing));
}
// 关闭后允许补收丢失的释放；参数 now/keyDown 为时刻及可选测试探针。
void Host::UpdateInputCapture(uint64_t now,bool (*keyDown)(int)) {
    size_t recovered=0;
    if(!view.open && now>=releaseUntil) {
        if(!keyDown) keyDown=PhysicalKeyDown;
        for(size_t i=0;i<swallowed.size();++i) if(swallowed[i] && !keyDown((int)i)) { swallowed[i]=false; releasedKeys[i]=true; ++recovered; }
        const int mouseKeys[]={VK_LBUTTON,VK_RBUTTON,VK_MBUTTON};
        for(size_t i=0;i<swallowedMouse.size();++i) if(swallowedMouse[i] && !keyDown(mouseKeys[i])) { swallowedMouse[i]=false; releasedMouse[i]=true; ++recovered; }
    }
    bool capture=view.open || now<releaseUntil || std::any_of(swallowed.begin(),swallowed.end(),[](bool value){ return value; })
        || std::any_of(swallowedMouse.begin(),swallowedMouse.end(),[](bool value){ return value; });
    bool changed=captures.exchange(capture)!=capture;
    if(recovered && diagnostic) diagnostic("输入释放恢复：已松开但未收到释放消息的项目="+std::to_string(recovered)+"；"+DescribeInputState());
    if(changed && diagnostic) diagnostic("输入隔离切换："+DescribeInputState());
}
// 参数 assets 为旧目录或过时代数的资源对象；这里只排队，由正常帧启动后台销毁。
void Host::RetireModuleAssets(std::shared_ptr<ModuleAssets> assets) {
    if(assets) moduleAssetsRetiredPending.push_back(std::move(assets));
}
// 推进资源回收任务；后台析构可能等待解码线程，因此绝不在游戏帧直接执行。
void Host::PumpModuleAssetRetirements() {
    for(auto it=moduleAssetsRetirements.begin();it!=moduleAssetsRetirements.end();) {
        if(it->valid() && it->wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            try { it->get(); } catch(...) {}
            it=moduleAssetsRetirements.erase(it);
        } else ++it;
    }
    for(size_t i=0;i<moduleAssetsRetiredPending.size();) {
        auto assets=moduleAssetsRetiredPending[i];
        try {
            auto task=std::async(std::launch::async,[assets]{assets->Shutdown(true);});
            moduleAssetsRetirements.push_back(std::move(task));
            moduleAssetsRetiredPending.erase(moduleAssetsRetiredPending.begin()+static_cast<std::ptrdiff_t>(i));
        } catch(...) {
            // 启动失败时保留 shared 所有权，下一帧重试，不能在此处触发可能阻塞的析构。
            ++i;
        }
    }
}
// 清理本 Mod 创建的 SRV；游戏原生纹理不进入本缓存。
void Host::ClearPreviewTextures() {
    for(auto& [key,entry]:modulePreviewTextures) {
        (void)key;
        if(entry.view) entry.view->Release();
    }
    modulePreviewTextures.clear();modulePreviewBytes=0;
}
// 按当前服装目录代数异步建立资源映射；过时结果会被丢弃并后台回收。
void Host::SyncModuleAssets() {
    auto& customization=view.customization;
    const uint64_t generation=customization.generation;
    auto catalog=customization.catalog;
    if(observedModuleCatalogGeneration!=generation) {
        observedModuleCatalogGeneration=generation;
        moduleAssetsFailedGeneration=UINT64_MAX;
        moduleAssetsActiveGeneration=UINT64_MAX;
        ClearPreviewTextures();
        RetireModuleAssets(std::move(moduleAssets));
    }

    if(moduleAssetsBuilding.valid() && moduleAssetsBuilding.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        const uint64_t builtGeneration=moduleAssetsBuildingGeneration;
        try {
            auto result=moduleAssetsBuilding.get();
            if(result.first && catalog && builtGeneration==generation) {
                moduleAssets=std::move(result.first);
                moduleAssetsActiveGeneration=generation;
                ++customization.previewMetadataGeneration;
                if(diagnostic) for(const auto& message:result.second) diagnostic("图片资源："+message);
            } else RetireModuleAssets(std::move(result.first));
        } catch(...) {
            if(builtGeneration==generation) {
                moduleAssetsFailedGeneration=generation;
                customization.status=Tr(Tx::host_assets_failed);
            }
        }
    }

    if(catalog && !moduleAssets && !moduleAssetsBuilding.valid() && moduleAssetsFailedGeneration!=generation) {
        const auto gameRoot=view.game,pluginRoot=view.home;
        auto snapshot=catalog;
        moduleAssetsBuildingGeneration=generation;
        try {
            moduleAssetsBuilding=std::async(std::launch::async,[gameRoot,pluginRoot,snapshot]{
                std::vector<std::string> diagnostics;
                auto assets=std::make_shared<ModuleAssets>(gameRoot,pluginRoot,snapshot,diagnostics);
                assets->SetCacheLimits(kPreviewCacheImages,kPreviewCacheBytes);
                return ModuleAssetsBuild{std::move(assets),std::move(diagnostics)};
            });
        } catch(...) {
            moduleAssetsFailedGeneration=generation;
            customization.status=Tr(Tx::host_assets_task_failed);
        }
    }
    PumpModuleAssetRetirements();
}
// 参数 key/pixels/width/height 为服装键、RGBA像素和尺寸；纹理仅在缓存准入后创建。
ImTextureID Host::UploadPreviewPixels(const CustomizationKey& key,const unsigned char* pixels,int width,int height) {
    if(!initialized || !device || !pixels || width<=0 || height<=0
        || width>kPreviewMaximumDimension || height>kPreviewMaximumDimension) return nullptr;
    const size_t pixelWidth=static_cast<size_t>(width),pixelHeight=static_cast<size_t>(height);
    if(pixelWidth>std::numeric_limits<size_t>::max()/pixelHeight/4) return nullptr;
    const size_t bytes=pixelWidth*pixelHeight*4;
    if(bytes>kPreviewCacheBytes || pixelWidth*4>std::numeric_limits<UINT>::max()) return nullptr;

    auto found=modulePreviewTextures.find(key);
    if(found!=modulePreviewTextures.end() && found->second.width==width && found->second.height==height) {
        found->second.lastUsedFrame=modulePreviewFrame;
        return static_cast<ImTextureID>(static_cast<void*>(found->second.view));
    }
    PerformanceStageScope uploadTiming(view.performance->current.upload);++view.performance->current.uploads;
    if(found!=modulePreviewTextures.end()) {
        if(found->second.view) found->second.view->Release();
        modulePreviewBytes-=found->second.bytes;
        modulePreviewTextures.erase(found);
    }

    while(modulePreviewTextures.size()>=kPreviewCacheImages || modulePreviewBytes>kPreviewCacheBytes-bytes) {
        auto oldest=modulePreviewTextures.end();
        for(auto it=modulePreviewTextures.begin();it!=modulePreviewTextures.end();++it) {
            if(it->second.lastUsedFrame==modulePreviewFrame) continue;
            if(oldest==modulePreviewTextures.end() || it->second.lastUsedFrame<oldest->second.lastUsedFrame) oldest=it;
        }
        // 本帧已使用的纹理必须活到 RenderDrawData 结束；空间不足时本张显示占位图。
        if(oldest==modulePreviewTextures.end()) return nullptr;
        if(oldest->second.view) oldest->second.view->Release();
        modulePreviewBytes-=oldest->second.bytes;
        modulePreviewTextures.erase(oldest);
    }

    D3D11_TEXTURE2D_DESC textureDesc{};
    textureDesc.Width=static_cast<UINT>(width);textureDesc.Height=static_cast<UINT>(height);
    textureDesc.MipLevels=1;textureDesc.ArraySize=1;textureDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count=1;textureDesc.Usage=D3D11_USAGE_DEFAULT;textureDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{};initial.pSysMem=pixels;
    initial.SysMemPitch=static_cast<UINT>(pixelWidth*4);initial.SysMemSlicePitch=static_cast<UINT>(bytes);
    ID3D11Texture2D* texture=nullptr;
    const HRESULT textureCreated=device->CreateTexture2D(&textureDesc,&initial,&texture);
    if(FAILED(textureCreated) || !texture) { if(texture) texture->Release();return nullptr; }
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};viewDesc.Format=textureDesc.Format;
    viewDesc.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;viewDesc.Texture2D.MostDetailedMip=0;viewDesc.Texture2D.MipLevels=1;
    ID3D11ShaderResourceView* view=nullptr;
    const HRESULT created=device->CreateShaderResourceView(texture,&viewDesc,&view);
    texture->Release();
    if(FAILED(created) || !view) { if(view) view->Release();return nullptr; }

    modulePreviewTextures.emplace(key,PreviewTextureEntry{view,width,height,bytes,modulePreviewFrame});
    modulePreviewBytes+=bytes;
    return static_cast<ImTextureID>(static_cast<void*>(view));
}
// 参数 knownLuma 为实际插件识别；后台读取与显示器查询不阻塞游戏帧，也不写回其他 Mod。
UiWhiteDecision Host::SyncUiWhite(bool knownLuma) {
    if(view.uiWhiteNits>0 || !knownLuma) return ResolveUiWhite(view.uiWhiteNits,{});
    if(uiColorProfileGame!=view.game) {uiColorProfile={};nextUiColorProfileRead=0;}
    if(uiColorProfilePending.valid() && uiColorProfilePending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {auto profile=uiColorProfilePending.get();if(uiColorProfileGame==view.game) uiColorProfile=std::move(profile);}
        catch(...) {uiColorProfile={};}
    }
    const auto now=GetTickCount64();
    if(!uiColorProfilePending.valid() && now>=nextUiColorProfileRead) {
        uiColorProfileGame=view.game;nextUiColorProfileRead=now+1000;
        const auto file=view.game/"ReShade.ini";const auto gameWindow=window;
        // 参数 file/gameWindow 为只读配置与窗口；任务不捕获宿主对象，关闭时不产生悬空访问。
        try {uiColorProfilePending=view.searchExecutor->Submit([file,gameWindow] {return ReadUiColorProfile(file,gameWindow);});}
        catch(...) { /* 后台资源暂不可用时保留已知快照，下一轮刷新重试。 */ }
    }
    return ResolveUiWhite(0,uiColorProfile);
}
// 初始化曲库、收藏和 ImGui；参数 home/game 为工作资源与游戏目录。
void Host::Init(const fs::path& home,const fs::path& game) {
    std::lock_guard lock(mutex);
    if(context) return;
    view.home=home; view.game=game; view.ReloadStyle(); view.LoadSavedUiState();
    auto old=ImGui::GetCurrentContext(); context=ImGui::CreateContext();
    SetupStyle(view.fontSize); view.fontDirty=false; ImGui::SetCurrentContext(old);
    // 为服装卡片提供按目录代数校验的 CPU 像素快照；不向 ImGui 传递游戏裸纹理。
    view.customization.previewProvider=[this](const CustomizationItem& item,bool requestVisible) {
        CustomizationPreview preview;
        if(!moduleAssets || moduleAssetsActiveGeneration!=view.customization.generation) return preview;
        if(modulePreviewStyle!=view.customization.previewStyle) {ClearPreviewTextures();modulePreviewStyle=view.customization.previewStyle;}
        const auto asset=moduleAssets->Peek(item,requestVisible,modulePreviewStyle);
        preview.width=asset.width;preview.height=asset.height;preview.source=asset.source;
        preview.fallback=asset.fallback;preview.loading=asset.loading;
        preview.contentX=asset.contentX;preview.contentY=asset.contentY;preview.contentWidth=asset.contentWidth;preview.contentHeight=asset.contentHeight;
        if(asset.rgbaOwner && !asset.rgbaOwner->empty() && asset.width>0 && asset.height>0
            && asset.width<=kPreviewMaximumDimension && asset.height<=kPreviewMaximumDimension) {
            const size_t width=static_cast<size_t>(asset.width),height=static_cast<size_t>(asset.height);
            if(width<=std::numeric_limits<size_t>::max()/height/4) {
                const size_t required=width*height*4;
                const auto* pixels=asset.rgbaPixels?asset.rgbaPixels:asset.rgbaOwner->data();
                const uintptr_t begin=reinterpret_cast<uintptr_t>(asset.rgbaOwner->data());
                const uintptr_t address=reinterpret_cast<uintptr_t>(pixels);
                const size_t ownerSize=asset.rgbaOwner->size();
                if(address>=begin && address-begin<=ownerSize && required<=ownerSize-static_cast<size_t>(address-begin)) {
                    preview.rgbaOwner=asset.rgbaOwner;
                    preview.rgbaPixels=pixels;
                }
            }
        }
        return preview;
    };
    // UI 在该回调期间持有 rgbaOwner；这里只在 DX11 帧线程同步复制像素并缓存 SRV。
    view.customization.uploadPreviewPixels=[this](const CustomizationKey& key,const unsigned char* pixels,int width,int height) {
        return UploadPreviewPixels(key,pixels,width,height);
    };
    view.Refresh();
}
// 绑定加载器的图形对象；参数 chain/newDevice/newContext 为交换链及设备。
bool Host::Attach(IDXGISwapChain* chain,ID3D11Device* newDevice,ID3D11DeviceContext* newContext) {
    std::lock_guard lock(mutex); if(!context || !chain) return false;
    ContextScope scope(context); DXGI_SWAP_CHAIN_DESC desc{}; if(FAILED(chain->GetDesc(&desc))) return false;
    if(initialized) {
        if(device==newDevice && window==desc.OutputWindow) return true;
        ResetInputState("图形设备或窗口重绑");
        ClearPreviewTextures();
        uiColorRenderer.Reset();lastUiColorDiagnostic.clear();
        lastDisplayWidth=lastDisplayHeight=0;lastBufferWidth=lastBufferHeight=0;appliedUiScale=0.0f;view.windowLayoutDirty=true;
        ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); initialized=false;
        if(previous && (WNDPROC)GetWindowLongPtrW(window,GWLP_WNDPROC)==SearchWndProc) {
            SetWindowLongPtrW(window,GWLP_WNDPROC,(LONG_PTR)previous);previous=nullptr;
        }
    }
    if(window!=desc.OutputWindow) previous=nullptr;
    window=desc.OutputWindow; device=newDevice; deviceContext=newContext;
    if(!ImGui_ImplWin32_Init(window)) return false;
    if(!ImGui_ImplDX11_Init(device,deviceContext)) { ImGui_ImplWin32_Shutdown(); return false; }
    // 等所有 Mod 的 D3DInit 都完成后，在首个 OnFrame 安装窗口链头，避免歌词窗口先消费快捷键。
    initialized=true; return true;
}
// 实测游戏每帧约只取一条消息，按键最多排队 1.5 秒，输入法每键消息更多所以更卡。
// 窗口消息与帧回调同线程，这里直接取走并走完整窗口链；面板打开时这些输入本来就不交给游戏。
void Host::PumpInputMessages() {
    if(!view.open || !window) return;
    MSG message{};
    // 单帧设上限，避免异常消息来源长时间占住帧回调。
    for(int count=0;count<64;++count) {
        if(!PeekMessageW(&message,window,WM_KEYFIRST,WM_IME_COMPOSITION,PM_REMOVE)
            && !PeekMessageW(&message,window,WM_IME_SETCONTEXT,WM_IME_KEYUP,PM_REMOVE)) return;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}
// 转发窗口消息；参数 hwnd/message/w/l 为系统消息。
LRESULT CALLBACK SearchWndProc(HWND hwnd,UINT message,WPARAM w,LPARAM l) { return App().Message(hwnd,message,w,l); }
// 截获完整输入序列，同时保留系统 IME 默认处理；参数 hwnd/message/w/l 为原始消息。
LRESULT Host::Message(HWND hwnd,UINT message,WPARAM w,LPARAM l) {
    const bool inputMessage=message==WM_CHAR || message==WM_IME_COMPOSITION;
    const auto arrived=PerformanceNow();if(inputMessage) view.performance->Input();
    view.performance->messageThread.store(GetCurrentThreadId(),std::memory_order_relaxed);
    bool useDefault=false;
    LRESULT result=0;
    {
        std::lock_guard lock(mutex);
        if(inputMessage) view.performance->InputLock(PerformanceNow()-arrived);
        if(message==WM_KEYDOWN || message==WM_CHAR) {
            // 测试或非队列消息没有有效的消息时间，异常大的差值不计入。
            const DWORD waited=GetTickCount()-static_cast<DWORD>(GetMessageTime());
            if(waited<60000) view.performance->QueueDelay(waited);
        }
        result=HandleMessage(hwnd,message,w,l,useDefault);
    }
    if(!useDefault) return result;
    // 系统输入法的默认处理可能跨进程等待，放到锁外，不让帧回调跟着等。
    const auto started=PerformanceNow();
    result=DefWindowProcW(hwnd,message,w,l);
    if(message!=WM_INPUT) view.performance->ImeDefault(PerformanceNow()-started);
    return result;
}
// 参数 hwnd/message/w/l 为系统消息，useDefault 置位表示需要在锁外调用系统默认处理。
LRESULT Host::HandleMessage(HWND hwnd,UINT message,WPARAM w,LPARAM l,bool& useDefault) {
    // 关闭面板仍消费已捕获按键的释放，防止游戏收到孤立 key-up。
    bool key=message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_KEYUP || message==WM_SYSKEYUP;
    bool down=message==WM_KEYDOWN || message==WM_SYSKEYDOWN;
    if(!context || !initialized) return previous?CallWindowProcW(previous,hwnd,message,w,l):DefWindowProcW(hwnd,message,w,l);
    ContextScope scope(context);
    // 新一轮按下必须完整转发，不能因上一次缺失释放而吞掉新一轮释放。
    if(key && down) releasedKeys[w&255]=false;
    if(message==WM_LBUTTONDOWN) releasedMouse[0]=false;
    if(message==WM_RBUTTONDOWN) releasedMouse[1]=false;
    if(message==WM_MBUTTONDOWN) releasedMouse[2]=false;
    if(key && down && w==(WPARAM)view.shortcut && (GetKeyState(VK_CONTROL)&0x8000) && !(l&(1LL<<30))) {
        if(!view.composing) {
            // 已打开时不关闭，改为全选搜索文字；关闭用 Esc 或点击窗口外部。
            if(view.open) view.RequestSearchFocus();
            else {
                view.open=true; view.ClearActions();
                view.listNavigation=true; view.horizontalNavigation=view.mode==SearchMode::Songs; releaseUntil=GetTickCount64()+120;
                captures=true;
                if(view.onFirstOpen) {auto resolve=std::move(view.onFirstOpen);view.onFirstOpen=nullptr;resolve();} view.OnOpened();
                if(view.onOpen) view.onOpen();
            }
            ImGui::GetIO().ClearInputKeys();
        }
        swallowed[w&255]=true; UpdateInputCapture(GetTickCount64());
        if(diagnostic) diagnostic("搜索快捷键："+DescribeInputState());
        return 0;
    }
    if(message==WM_KILLFOCUS) {
        ResetInputState("窗口失焦");
    }
    // 截图覆盖层可能只发送顶层失活，不能只依赖编辑焦点的 WM_KILLFOCUS。
    if(message==WM_ACTIVATEAPP && !w) ResetInputState("应用失活");
    if(message==WM_ACTIVATE && LOWORD(w)==WA_INACTIVE) ResetInputState("窗口失活");
    // 连按两次的第二下可能落在定位成功、面板关闭之后；隔离期内的 Enter 不能漏给游戏开始演奏。
    if(key && down && w==VK_RETURN && !view.open && GetTickCount64()<releaseUntil) { swallowed[VK_RETURN]=true; UpdateInputCapture(GetTickCount64()); return 0; }
    if(view.open) {
        bool popup=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopup);
        bool navigate=view.listNavigation && !popup;
        if(message==WM_LBUTTONDOWN) swallowedMouse[0]=true;
        if(message==WM_RBUTTONDOWN) swallowedMouse[1]=true;
        if(message==WM_MBUTTONDOWN) swallowedMouse[2]=true;
        if(message==WM_LBUTTONUP) swallowedMouse[0]=releasedMouse[0]=false;
        if(message==WM_RBUTTONUP) swallowedMouse[1]=releasedMouse[1]=false;
        if(message==WM_MBUTTONUP) swallowedMouse[2]=releasedMouse[2]=false;
        if(key && !down) releasedKeys[w&255]=false;
        if(message==WM_IME_STARTCOMPOSITION) { view.composing=true; view.imeGuard=true;view.customization.ResetBodyClick();view.ResetSongBodyClick();if(view.invalidateSongNavigation) view.invalidateSongNavigation(); }
        if(message==WM_IME_ENDCOMPOSITION) { view.composing=false; view.imeGuard=true; }
        if(key && down) {
            if(w!=VK_PROCESSKEY) swallowed[w&255]=true;
            bool ime=view.composing || view.imeGuard;
            // 搜索框要接收字母输入，预览和换装用 Ctrl 组合键，且只响应首次按下。
            if(!ime && !popup && view.mode!=SearchMode::Songs && !(l&(1LL<<30)) && (w=='P' || w=='E') && (GetKeyState(VK_CONTROL)&0x8000)) {
                (w=='P'?view.requestPreview:view.requestEquip)=true;
                return 0;
            }
            // 面板打开时录制 15 秒性能数据，结束后自动导出；入口由 kPerformanceRecordingEnabled 控制。
            if(kPerformanceRecordingEnabled && w==VK_F9 && message==WM_KEYDOWN && !(l&(1LL<<30)) && (GetKeyState(VK_CONTROL)&0x8000)) {view.requestPerformanceRecord=true;return 0;}
            // Tab 只切顶部主标签，Ctrl+Tab 回切；Shift+Tab 是 Steam 覆盖层快捷键，只吞掉不响应。
            if(!ime && w==VK_TAB && message==WM_KEYDOWN) {
                if(!popup && !(l&(1LL<<30)) && !(GetKeyState(VK_SHIFT)&0x8000)) view.tabMove+=(GetKeyState(VK_CONTROL)&0x8000)?-1:1;
                return 0;
            }
            // 左右留给难度和结果导航；改字时用 Ctrl+←→ 按字符移动光标。
            if(!ime && navigate && (w==VK_LEFT || w==VK_RIGHT) && (GetKeyState(VK_CONTROL)&0x8000)) {
                view.textRequest.cursorMove+=(w==VK_LEFT?-1:1)*std::max(1,(int)(l&0xFFFF));
                return 0;
            }
            if(!ime && !(l&(1LL<<30))) {
                if(navigate && w==VK_RETURN) view.PressEnter(GetTickCount64());
                if(!popup && w==VK_ESCAPE) view.requestEscape=true;
            }
            if(!ime && navigate) {
                int repeats=std::max(1,(int)(l&0xFFFF));
                if(view.mode==SearchMode::Songs) {
                    if(w==VK_UP) view.move-=repeats;
                    if(w==VK_DOWN) view.move+=repeats;
                    if(w==VK_LEFT) view.difficultyMove-=repeats;
                    if(w==VK_RIGHT) view.difficultyMove+=repeats;
                } else {
                    if(w==VK_UP) view.itemMoves.emplace_back(CustomizationNavigation::Up,repeats);
                    if(w==VK_DOWN) view.itemMoves.emplace_back(CustomizationNavigation::Down,repeats);
                    if(view.horizontalNavigation) {
                        if(w==VK_LEFT) view.itemMoves.emplace_back(CustomizationNavigation::Left,repeats);
                        if(w==VK_RIGHT) view.itemMoves.emplace_back(CustomizationNavigation::Right,repeats);
                        if(w==VK_HOME) view.itemMoves.emplace_back(CustomizationNavigation::Home,1);
                        if(w==VK_END) view.itemMoves.emplace_back(CustomizationNavigation::End,1);
                        if(w==VK_PRIOR) view.itemMoves.emplace_back(CustomizationNavigation::PageUp,repeats);
                        if(w==VK_NEXT) view.itemMoves.emplace_back(CustomizationNavigation::PageDown,repeats);
                    }
                    if(view.horizontalNavigation && w==VK_SPACE && !(l&(1LL<<30))) view.requestEnter=true;
                }
            }
            // IME 组合键不交给 ImGui 导航，但系统仍需接收以取消组词和显示候选。
            if(ime && (w==VK_TAB || w==VK_RETURN || w==VK_ESCAPE || w==VK_SPACE || w==VK_UP || w==VK_DOWN || w==VK_LEFT || w==VK_RIGHT)) {useDefault=true;return 0;}
        }
        if(key && !down && w==VK_RETURN && view.composing) FinishComposition(hwnd);
        if(key && !down && !view.composing && (w==VK_RETURN || w==VK_ESCAPE || w==VK_SPACE || w==VK_PROCESSKEY)) view.imeGuard=false;
        // 列表快捷键只进入 View 的动作队列，避免同时触发 ImGui 光标或焦点导航。
        if(key && !view.composing && !view.imeGuard
            && ((navigate && (w==VK_UP || w==VK_DOWN || w==VK_RETURN
                || (view.horizontalNavigation && (w==VK_LEFT || w==VK_RIGHT
                    || (view.mode!=SearchMode::Songs && (w==VK_HOME || w==VK_END || w==VK_PRIOR || w==VK_NEXT || w==VK_SPACE))))))
                || (!popup && w==VK_ESCAPE))) {
            if(!down) swallowed[w&255]=false;
            return 0;
        }
        ImGui_ImplWin32_WndProcHandler(hwnd,message,w,l);
        if((message>=WM_IME_STARTCOMPOSITION && message<=WM_IME_COMPOSITION) || (message>=WM_IME_SETCONTEXT && message<=WM_IME_KEYUP)) {useDefault=true;return 0;}
        if(key || message==WM_CHAR || message==WM_SYSCHAR || message==WM_INPUT || (message>=WM_MOUSEFIRST && message<=WM_MOUSELAST)) {
            if(key && !down) swallowed[w&255]=false;
            useDefault=message==WM_INPUT;return 0;
        }
    } else if(message==WM_LBUTTONUP && (swallowedMouse[0] || releasedMouse[0])) { swallowedMouse[0]=releasedMouse[0]=false; return 0; }
    else if(message==WM_RBUTTONUP && (swallowedMouse[1] || releasedMouse[1])) { swallowedMouse[1]=releasedMouse[1]=false; return 0; }
    else if(message==WM_MBUTTONUP && (swallowedMouse[2] || releasedMouse[2])) { swallowedMouse[2]=releasedMouse[2]=false; return 0; }
    else if(key && !down && (swallowed[w&255] || releasedKeys[w&255])) { swallowed[w&255]=releasedKeys[w&255]=false; return 0; }
    else if(message==WM_CHAR && GetTickCount64()<releaseUntil) return 0;
    return previous?CallWindowProcW(previous,hwnd,message,w,l):DefWindowProcW(hwnd,message,w,l);
}
// 绘制时短暂持有后缓冲，不妨碍 DML 的 ResizeBuffers；参数 chain 为交换链。
void Host::Frame(IDXGISwapChain* chain) {
    std::lock_guard lock(mutex); if(!initialized) return;
    PerformanceFrameScope performance(*view.performance,!view.performance->active);
    view.performance->frameThread.store(GetCurrentThreadId(),std::memory_order_relaxed);
    ++modulePreviewFrame;
    if(!preview && !previous) {
        auto current=(WNDPROC)GetWindowLongPtrW(window,GWLP_WNDPROC);
        if(current==SearchWndProc) { ResetInputState("窗口输入链状态异常");view.status=Tr(Tx::host_input_chain);return; }
        SetLastError(0);
        auto old=SetWindowLongPtrW(window,GWLP_WNDPROC,(LONG_PTR)SearchWndProc);
        if(!old) { ResetInputState("窗口输入隔离安装失败");view.status=Tr(Tx::host_input_install);return; }
        previous=(WNDPROC)old;
    }
    ContextScope scope(context);
    {PerformanceStageScope stage(view.performance->current.poll);view.Poll();}
    {PerformanceStageScope stage(view.performance->current.assets);SyncModuleAssets();}
    bool wasOpen=view.open;
    // 关闭后持续隔离仍按住的按键和鼠标，不能仅靠固定延迟放行，避免 Enter 长按开始演奏。
    UpdateInputCapture(GetTickCount64());
    if(!view.open && !preview) return;
    // 每帧读取真实后缓冲与 Win32 客户区：游戏内改分辨率时自动重算缩放并重新居中，避免窗口偏出屏幕或缩成旧尺寸。
    ID3D11Texture2D* buffer=nullptr;
    if(FAILED(chain->GetBuffer(0,IID_PPV_ARGS(&buffer)))) return;
    D3D11_TEXTURE2D_DESC bufferDesc{};buffer->GetDesc(&bufferDesc);buffer->Release();
    RECT clientRect{};
    if(!GetClientRect(window,&clientRect)) return;
    const int clientWidth=clientRect.right-clientRect.left,clientHeight=clientRect.bottom-clientRect.top;
    if(clientWidth<=0 || clientHeight<=0 || !bufferDesc.Width || !bufferDesc.Height) return;
    const float targetScale=ResolveUiScale(view.uiScale,static_cast<float>(clientWidth),static_cast<float>(clientHeight));
    const bool resolutionChanged=clientWidth!=lastDisplayWidth || clientHeight!=lastDisplayHeight
        || bufferDesc.Width!=lastBufferWidth || bufferDesc.Height!=lastBufferHeight;
    if(resolutionChanged) {
        if(lastDisplayWidth>0 && lastDisplayHeight>0) view.windowLayoutDirty=true;
        lastDisplayWidth=clientWidth;lastDisplayHeight=clientHeight;
        lastBufferWidth=bufferDesc.Width;lastBufferHeight=bufferDesc.Height;
        if(diagnostic) diagnostic("界面分辨率：客户区 "+std::to_string(clientWidth)+"x"+std::to_string(clientHeight)
            +"，后缓冲 "+std::to_string(bufferDesc.Width)+"x"+std::to_string(bufferDesc.Height)
            +"，缩放 "+std::to_string(static_cast<int>(std::lround(targetScale*100.0f)))+"%（配置="+FormatUiScaleSetting(view.uiScale)+"）");
    }
    if(std::abs(targetScale-appliedUiScale)>=0.005f) {
        appliedUiScale=targetScale;
        SetUiScale(targetScale);
        view.fontDirty=true;view.styleDirty=true;view.windowLayoutDirty=true;
    }
    if(view.fontDirty) {
        ImGui_ImplDX11_InvalidateDeviceObjects(); ImGui::GetIO().Fonts->Clear();
        SetupStyle(view.fontSize,appliedUiScale>0.0f?appliedUiScale:targetScale);
        view.fontDirty=false; view.styleDirty=false;
    }
    if(view.styleDirty) { ApplyUiTheme(ImGui::GetStyle()); view.styleDirty=false; }
    // UI 与鼠标继续使用 Win32 客户区坐标，只有 DX11 视口和裁剪转换到后缓冲像素。
    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame();
    auto& io=ImGui::GetIO();
    if(io.DisplaySize.x<=0 || io.DisplaySize.y<=0) return;
    io.DisplayFramebufferScale={bufferDesc.Width/io.DisplaySize.x,bufferDesc.Height/io.DisplaySize.y};
    ImGui::NewFrame();
    {PerformanceStageScope stage(view.performance->current.draw);view.Draw();ImGui::Render();}
    if(wasOpen && !view.open) {
        view.ResetSongBodyClick();if(view.invalidateSongNavigation) view.invalidateSongNavigation();
        if(view.customization.invalidateModuleLocate) view.customization.invalidateModuleLocate();
        view.ClearActions(); releaseUntil=GetTickCount64()+120; ImGui::GetIO().ClearInputKeys();
        if(diagnostic) diagnostic("搜索面板关闭："+DescribeInputState());
    }
    buffer=nullptr; ID3D11RenderTargetView* target=nullptr;
    PerformanceStageScope rendering(view.performance->current.render);
    if(SUCCEEDED(chain->GetBuffer(0,IID_PPV_ARGS(&buffer)))) {
        device->CreateRenderTargetView(buffer,nullptr,&target);
    }
    if(target) {
        // 十位后缓冲也可能是 SDR；自动适配要求官方命名的 Luma 同时存在。
        const bool knownLuma=HasKnownDivaLuma();
        const auto output=ResolveUiColorOutput(view.uiOutputMode,bufferDesc.Format,knownLuma);
        const auto white=output==UiColorOutput::Legacy?UiWhiteDecision{}:SyncUiWhite(knownLuma);
        HRESULT colorResult=S_OK;
        if(output==UiColorOutput::Legacy) {
            uiColorRenderer.Reset();
            ID3D11RenderTargetView* previousTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{}; ID3D11DepthStencilView* depth=nullptr;
            deviceContext->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,previousTargets,&depth);
            deviceContext->OMSetRenderTargets(1,&target,nullptr); ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            deviceContext->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,previousTargets,depth);
            for(auto rt:previousTargets) if(rt) rt->Release();if(depth) depth->Release();
        } else {
            colorResult=uiColorRenderer.Render(device,deviceContext,buffer,target,ImGui::GetDrawData(),output,white.nits,&view.hdrBackgroundBounds);
        }
        const auto colorDiagnostic=std::string("界面色彩：")+UiColorOutputName(output)+"；配置="+view.uiOutputMode
            +"；后缓冲格式="+std::to_string(bufferDesc.Format)+"；已知 Luma="+(knownLuma?"是":"否")
            +"；界面白亮度="+std::to_string(white.nits)+" 尼特；亮度来源="+white.source
            +"；Luma 显示模式="+(uiColorProfile.displayMode?std::to_string(*uiColorProfile.displayMode):"未知")+"；结果="+std::to_string(colorResult)
            +(FAILED(colorResult)?"；本帧未提交界面，请检查图形设备或将 ui_color_output 设为 sdr 回退":"");
        if(colorDiagnostic!=lastUiColorDiagnostic) {lastUiColorDiagnostic=colorDiagnostic;if(diagnostic) diagnostic(colorDiagnostic);}
        target->Release();
    }
    if(buffer) buffer->Release();
}
// 仅在宿主控制的正常关闭流程清理。
void Host::Shutdown() {
    std::lock_guard lock(mutex); if(!context) return;
    ResetInputState("宿主关闭");
    ClearPreviewTextures();
    uiColorRenderer.Reset();lastUiColorDiagnostic.clear();
    // 仅受控的预览或测试退出调用此处；等待副本任务结束，防止工作线程跨过 CRT 静态资源销毁。
    // 游戏帧和 DllMain 不调用 Shutdown，不能把这些等待挪到游戏生命周期回调。
    if(view.pending.valid()) view.pending.wait();
    if(view.searching.valid()) view.searching.wait();
    if(view.themeSave.valid()) view.themeSave.wait();
    if(view.scaleSave.valid()) view.scaleSave.wait();
    if(view.customization.pending.valid()) view.customization.pending.wait();
    if(view.customization.searching.valid()) view.customization.searching.wait();
    if(moduleAssetsBuilding.valid()) {
        moduleAssetsBuilding.wait();
        try { auto result=moduleAssetsBuilding.get();if(result.first) result.first->Shutdown(true); } catch(...) {}
    }
    if(moduleAssets) { moduleAssets->Shutdown(true);moduleAssets.reset(); }
    for(auto& assets:moduleAssetsRetiredPending) if(assets) assets->Shutdown(true);
    moduleAssetsRetiredPending.clear();
    for(auto& task:moduleAssetsRetirements) if(task.valid()) { task.wait();try {task.get();}catch(...){} }
    moduleAssetsRetirements.clear();
    ContextScope scope(context);
    if(initialized) { ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); initialized=false; }
    if(previous && (WNDPROC)GetWindowLongPtrW(window,GWLP_WNDPROC)==SearchWndProc) SetWindowLongPtrW(window,GWLP_WNDPROC,(LONG_PTR)previous);
    // 独立预览进程退出后由操作系统回收上下文，避免恢复已销毁的上下文。
}
}
