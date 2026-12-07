# 开发与 Agent 协作约定

本项目为 Windows x64 原生 C++ DivaModLoader 插件，这是人与 AI 协作开发的 Vibe Coding 项目，所有提交仍需可审阅的代码和可复现的验证。

## 先读什么

先读 README.md、docs/IMPLEMENTATION_HANDOFF.md、design/INTERACTION_SPEC.md；修改定位时同时阅读 docs/research/NATIVE_SELECTION_METHODS.md。docs/ACCEPTANCE.md 区分自动测试与实际游戏测试。

## 工作约定

- 日常修复、构建、测试和本地部署均沿用现有版本号，禁止擅自修改或自增（测试通过不构成自行升版授权）。当用户明确要求正式打包发布时：若已指定目标版本号或自增幅度则直接按其调整；若未指定则默认补丁号自增 `0.0.1`，不再额外询问。当用户仅要求推送到 GitHub 且未明确是否正式打包或指定版本号时，先询问是否需要升级版本号及目标版本号，确认后再处理。
- 使用中文沟通、注释和控制台提示，文本保存为 UTF-8。新增函数、方法、回调及参数要有中文说明。
- 玩家可见文案写入 locales/*.toml，不在代码里硬编码，规则见 docs/I18N.md。只支持简中、英文和日文。
- 命令以仓库根目录为工作目录；产物放在 build/ 或 artifacts/。不提交游戏文件、个人路径、完整运行日志、认证信息和部署备份。
- third_party/reference 仅供阅读且被忽略；构建依赖为 third_party/vendor，更新时记录来源、版本及许可证。
- 游戏内帧回调不得阻塞等待，不在 DllMain 中初始化业务；保留其他 Mod 的输入与函数 hook 链。
- 原生地址、结构偏移和游戏枚举统一写入 src/native_layout.h，并标注名字来源；上游没有名字的标 [自拟]，不把其他项目的枚举数值直接当作本构建的事实。
- 仅在已确认菜单、版本和对象上下文提交定位；用真实高亮、难度、风格确认成功，不能只读请求缓存。
- 不把自动模拟、界面预览、静态反汇编记为实际游戏通过。没有测过的风格、模式和构建应明确列出。
- 修改游戏内可见行为时，实机验收保留操作前后截图并检查图片；截图方式、权限和局限见 docs/GAME_SCREENSHOT_GUIDE.md，必要时配合独立字段读回。
- 用户已指定后续 DIVA 自动键盘实验统一使用 AutoHotkey；复用 scripts/research/run_page_experiment.py、diva_key.ahk 和只读 Frida 会话，详见 docs/research/AUTOMATED_PAGE_EXPERIMENTS.md。不得仅凭按键工具返回成功判定页面切换成功；逐步断言，失败即停。
- 部署需有用户授权、退出游戏、保存备份，只修改本 Mod。不得强制结束游戏、自动演奏或擅自改写其他 Mod、存档、加载顺序。
- 保留 QuantumSwitch、MikuMikuSwitchPlugin 等参考来源与致谢，不删除许可证和作者声明。

## 常用命令

```powershell
./scripts/build.ps1
./scripts/verify.ps1 -GameDirectory '游戏安装目录'
./scripts/package.ps1
```

不为小型可逆样式调整编写镜像测试，使用共用原生预览检查。定位、输入、来源解析等行为修改要补充有意义的回归。

如确需新增 Python，函数及参数加中文注释；交付时提供执行命令。包含多个参数时，首行仅放解释器和脚本，每个参数另起一行，缩进两个空格，用反斜杠连接。
