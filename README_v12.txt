【gbe_fork + InputFusion 融合版  v12】

完整的源码树，可以直接编出带融合层的 steam_api64.dll。

================================================
一、这个版本相对原版 gbe_fork 改了什么
================================================

1) premake5.lua
   把整个 ifusion/ 模块编进 steamclient / api_experimental，
   不再是外部 DLL 注入。改动见 modifications.diff 开头。

2) dll/steam_controller.cpp      <- 所有手柄相关改动都在这个文件
   v1   glyph 表（XBox360/XBoxOne/PS4/PS5 四家族）+ ifusion_StickXY 直读 SDL
   v5   SDL_Log 包进 #ifdef IFUSION_BUILTIN（不包的话 api_regular 编不过）
   v7   SetInputActionManifestFilePath / BWaitForData / BNewDataAvailable
        false -> true
   v8   EnableDeviceCallbacks 真正推送 SteamInputDeviceConnected_t
        （纯回调型游戏手柄不动的根因）
   v9   自动类型可刷新；glyph 查询 PS5 -> PS4 -> XBox360 兜底
   v10  类型检测移出查询路径，缓存 5 秒
   v11  GetInputTypeForHandle 按槽位回答，不再全进程一个全局类型
   v12  槽位背后换了设备时补发 断开 + 重连
        （Windows 重排 XInput 序号导致图标不跟手的根因）

3) libs/gamepad/gamepad.c
   没有改。扳机震动走的是 steam_controller.cpp 里直读 SDL，
   不依赖 gamepad 双轨。

4) 其它
   ifusion/ 目录本身是上游原样，没有改。
   VEH 白名单那处改动在 coldloader 代理工程里，不在这份树。

================================================
二、怎么编
================================================

  cd gbe_fork_inputfusion_latest
  build_win_premake_deps.bat       第一次编要跑，拉依赖
  build_win_premake.bat            生成 vs2026 工程

  然后编 api_experimental：

    "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" ^
      build\project\vs2026\win\api_experimental\api_experimental.vcxproj ^
      /p:Configuration=Release /p:Platform=x64

  产物：
    build\win\vs2026\release\experimental\x64\steam_api64.dll

  注意：如果最后报 file_dos_stub / sign_helper 的错误，
  但 dll 已经生成、时间戳是新的，那就是 post-build 签名步骤的问题，
  可以忽略 —— 看时间戳，不看返回码。

================================================
三、游戏侧配置
================================================

  <游戏目录>\steam_settings\
    steam_appid.txt
    InputFusion.ini
    controller\InGameControls.txt
    controller\glyphs\              可选，内置图标的游戏用不上

  环境变量（启动脚本里设，比改 ini 省事）：
    INPUTFUSION=1        开融合层
    INPUTFUSION_LOG=1    写 InputFusion.log（排查时才开，很占空间）

  注意 InGameControls.txt 里 btn_select 的合法写法是 BACK，
  写 CLICK 是不认的。

================================================
四、日志怎么看
================================================

  INPUTFUSION_LOG=1 时，日志写在与 steam_api64.dll 同目录的
  InputFusion.log。

  关键几行：

    SteamInput: sent DeviceConnected handle=N
    SteamInput: sent DeviceDisconnected handle=N (slot changed owner)
    SteamInput: GetInputTypeForHandle(N) -> PS5 (per-slot)
    SteamInput summary[shutdown]: GetDigitalActionData = N

  最后一行如果是 0，说明游戏压根没在读动作，多半是
  EnableDeviceCallbacks 那条链路又断了。

================================================
五、示例配置里都有什么（不知道该配哪个就看这里）
================================================

post_build\
  InputFusion_usage_zh.txt         << 先看这个，中文，从开关到排查全写了

post_build\steam_settings.EXAMPLE\
  InputFusion.EXAMPLE.ini          融合层全部配置项 + 环境变量对照表
  steam_appid.EXAMPLE.txt          游戏 appid，改名去掉 .EXAMPLE 即可
  configs.main.EXAMPLE.ini         gbe 自身的配置（联网、语言、成就等）
  controller.EXAMPLE\InGameControls.txt   动作集示例（16 个动作名）
  controller.EXAMPLE\MenuControls.txt     菜单动作集示例
  controller.EXAMPLE\glyphs\README.txt   图标目录到底什么时候需要

把这几个 .EXAMPLE 后缀去掉 = 当场能用的配置。

【三个环境变量，最常被漏】

  INPUTFUSION=1                    开融合层（覆盖 ini 的 BUILTIN）
  INPUTFUSION_LOG=1                写 InputFusion.log，排查完记得关
  INPUTFUSION_CONFIG_FILE=<路径>   把 ini 指到别处

每个 ini 开关也都有环境变量，值必须精确匹配，比如
GAMEPAD_API_XINPUT_VID_PID=DEVICE（写 1 无效）。完整对照表在
InputFusion.EXAMPLE.ini 的 [API] 段顶部。

【改了哪些文档】

  README_v12.txt                            本文件
  post_build\README.experimental.md         加了 InputFusion 一节
  README.md                                 末尾加了本构建的说明
  post_build\InputFusion_usage_zh.txt        新增，中文使用说明
  post_build\steam_settings.EXAMPLE\controller.EXAMPLE\glyphs\README.txt  新增
