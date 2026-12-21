# 小米摄像头查看器（Xiaomi Camera Viewer 汉化版）

> 本仓库为 [lubos-hnanicek/xiaomi-camera-viewer](https://github.com/lubos-hnanicek/xiaomi-camera-viewer) 的多语言 / 简体中文汉化分支（`nvidiaowner/xiaomi-camera-viewer-sgou`），采用**外置可选语言包架构**（`i18n-zh-CN.json`），支持自动跟随 Windows 系统语言或在 **文件 -> 首选项** 中一键热切换中/英文，并新增 Windows 中文字体自动回退（微软雅黑等）与 `.ttc` 字体集合支持。

一款原生 Windows 小米摄像头实时查看与控制客户端，重点支持 **CW400** 与 **CW500**，并实验性支持 **CW501D、CW300、C301、C701、C400、C500 与 CW700S**。单可执行程序架构，无需 Docker、无需 WSL、无需浏览器。

实时视频与音频直接通过局域网从摄像头传输到您的电脑。小米云端仅用于账号登录、获取设备列表、交换每次会话的加密密钥以及读写摄像头设置。

![自动网格中的四路摄像头画面](docs/screenshot.jpg)

自动网格中的四路摄像头画面（选中画面左下角显示快捷控制面板；图中画面为示意图）。

## 下载安装

根据您的 Windows 架构下载最新程序压缩包（解压即用）：

- [x64 应用程序包](https://github.com/nvidiaowner/xiaomi-camera-viewer-sgou/releases/latest/download/XiaomiViewer-win-x64.zip)
- [ARM64 应用程序包](https://github.com/nvidiaowner/xiaomi-camera-viewer-sgou/releases/latest/download/XiaomiViewer-win-arm64.zip)

以上链接仅包含程序运行包，用于调试的符号归档会单独附带在每次 GitHub Release 中。

### 程序更新

打开 **帮助 -> 检查更新...** 可检测本仓库 GitHub Releases 中的最新正式版。确认弹窗会展示更新日志与下载大小，在您点击 **下载并更新** 前不会下载任何文件。默认在启动后静默检查一次；若检测到新版本，主菜单栏会出现 **发现新版本** 按钮。可在 **文件 -> 首选项** 中取消勾选 **启动后自动检查更新**（手动检查仍可随时使用）。

更新过程支持下载进度显示与安装前取消，自动校验 GitHub 提供的 SHA-256 摘要、版本号与目标架构。独立更新程序仅在当前程序目录不可写时请求管理员权限，更新期间会安全停止正在进行的录制，完整保留账号、配置、录像及目录内其他无关文件；若替换或重启失败会自动尝试回滚并保留备份文件。

## 核心特性

- **多路实时监控**：支持单画面、2×2、3×3 及自动网格布局同时查看多台摄像头
- **硬件加速解码**：基于 Direct3D 11 Video Acceleration (D3D11VA) 实现 H.265 (HEVC) 与 H.264 硬解，解码帧留在 GPU 上直接渲染缩放
- **云台控制**：支持长按方向键或画面控制面板步进转动云台
- **实时收听**：支持单路监听摄像头麦克风音频（内置 Opus / G.711 / PCM 解码）
- **无损直录 MKV**：直接封装摄像头原始音视频流至 `.mkv`，无需重编码，保留原始画质且几乎不占 CPU
- **多路同步全局录制与内置回放器**：支持将所有在线画面与各设备音频同步录进单个多轨 MKV，并通过内置播放器网格同步回放
- **设备 MIoT 设置管理**：按型号适配 MIoT 规格表，支持夜视模式、HDR、画面翻转、移动侦测与灵敏度、追踪、补光灯、警报声、状态灯、录像模式及 SD 卡状态查看/维护
- **摄像头 SD 卡直连回放与导出**：无需米家 App，支持按日期/小时/片段浏览并回放 CW400、C400、C301、C701、国际版 CW300 及 CW500 双摄内置存储卡，支持多选导出原始 MP4 文件
- **双摄单连接复路**：CW500 / CW501D 两个独立镜头通过单一 P2P 会话同时显示为两个画面，不额外占用手机米家 App 连接名额
- **断线自动重连**：摄像头会话断开后自动按退避间隔重连
- **完整登录流程与本地加密**：支持图形验证码与二次验证，登录凭证使用 Windows DPAPI（当前用户密钥）加密存储
- **可选语言包与中文自动回退**：通过程序同目录的 `i18n-*.json`（默认内置 `i18n-zh-CN.json`）实现全界面、设备 MIoT 设置项与内置帮助文档的动态翻译；支持自动跟随 Windows 系统语言，也可在 **文件 -> 首选项 -> 界面语言** 随时切换中/英文或放入自定义语言包。同时支持 Windows `.ttf` 与 `.ttc` 字体（如微软雅黑），即使选择内置 `ProggyVector` / `ProggyClean` 也会自动合并系统中文字体回退，杜绝中文方块乱码

> 当前暂未实现双向语音对讲（仅支持单向收听）。

## 运行环境要求

- Windows 10 1809 及以上版本（x64 或 ARM64）
- 支持 Direct3D 11 Feature Level 11.0 及视频硬件加速的显卡（2014 年之后的 Intel / AMD / NVIDIA 显卡基本均满足）
- 摄像头与电脑需位于**同一局域网子网**（小米摄像头会拒绝跨网段连接，VPN 或跨路由 VLAN 无法使用）
- 小米账号（需选择与米家 App 一致的服务器地区）
- Windows 防火墙需允许本程序接收 UDP 流量，详见下方 [Windows 防火墙配置](#windows-防火墙配置)

## 快速上手

1. 运行 `XiaomiViewer.exe`，使用小米账号登录并选择对应服务器地区。所选地区必须与米家 App 一致（选错地区会返回空设备列表而非报错）。
2. 打开 **摄像头管理**，点击 **从账号刷新**，将需要监控的摄像头添加到网格（含共享给当前账号的设备；CW500 双摄会分别提供镜头 1 与镜头 2）。添加后即自动开始拉流。
3. 常用快捷键与鼠标操作：
   - 单击画面选中，`Tab` / `Shift+Tab` 切换选中设备
   - 双击画面或按 `F` 单画面聚焦，`Esc` 返回网格
   - 按住 `Alt` 并左键拖动画面可调整排列顺序（自动保存至 `%APPDATA%\XiaomiViewer\config.json`）
   - 方向键长按控制云台转动，`R` 录制所选摄像头，`Shift+R` 录制全部在线画面，`A` 收听/静音，`C` 显示/隐藏控制面板
   - 在实时或 SD 卡画面上**按住鼠标右键**局部放大（默认 2x，可在 **文件 -> 首选项** 调整，设为 `1.0` 关闭），按住同时移动鼠标平移
   - `F11` 全屏显示（隐藏菜单栏与工具栏），`Esc` 或 `F11` 退出全屏
   - `F1` 或 **帮助 -> 使用说明** 可随时查阅内置中文完整帮助手册

## 音频收听

按 `A` 或点击控制面板上的 **收听** 即可播放所选摄像头的麦克风声音。同一时间仅播放一台摄像头的音频，正在发声的画面底部会显示 `声音` 标记；音量可在 Windows 音量合成器中独立调节。

每路连接默认请求音频流（流量极小，可实现一键即时收听，且未收听时不消耗解码资源）。若某型号摄像头不兼容音频请求，可在 `config.json` 中为该摄像头设置 `"audio": false`。

## 协助适配新型号摄像头（摄像头诊断）

登录账号并关闭手机米家 App 实时预览后，打开 **帮助 -> 摄像头诊断...**，刷新并选择任意设备（包括未支持或未加入网格的型号），点击 **开始采集诊断信息**。采集期间仅暂停该设备的实时画面并在结束后自动恢复。

报告默认保存于 `%APPDATA%\XiaomiViewer\Diagnostics`，也支持使用程序包内附带的独立脚本 `collect-camera-diagnostics.ps1`（运行前请先关闭查看器）：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\collect-camera-diagnostics.ps1
```

诊断包不包含账号凭证、会话密钥与音视频画面，也不会自动上传；SD 卡目录摘要、固件查询与应用日志均为可选勾选项。分享前请务必检查文件内容并填写 `owner-report.txt`，详见 [docs/camera-diagnostics.md](docs/camera-diagnostics.md)。

## Windows 防火墙配置

本程序必须获准接收**入站 UDP**，否则任何摄像头都无法连接。

局域网发现与 CS2 握手均从随机本地端口向目标设备及网段广播地址的 `32108` 端口发包，而摄像头会从另一个随机高端口回复，Windows 防火墙会将其视为未匹配的入站数据包予以丢弃。

首次启动时 Windows 通常会弹出授权提示，请确保放行摄像头所在网络对应的配置文件（专用/公用）。若曾关闭或拒绝弹窗，需先删除防火墙中对应的**阻止规则**，或以管理员身份运行以下 PowerShell 命令放行（请将路径替换为实际解压位置）：

```powershell
New-NetFirewallRule -DisplayName "Xiaomi Camera Viewer" -Direction Inbound `
    -Program "C:\Apps\XiaomiViewer\XiaomiViewer.exe" `
    -Protocol UDP -Action Allow -Profile Private,Domain
```

## 录像与本地回放

- 按 `R` 或点击 **录制** 会将所选摄像头原始流无损封装写入 `视频\XiaomiViewer\<摄像头> <日期> <时间>.mkv`。可在 **视频流 -> 打开录像文件夹** 快速定位，或在 **文件 -> 首选项** 修改录像保存目录。
- 按 `Shift+R` 或点击 **录制全部画面** 会创建同步多轨 MKV（每路在线画面一条视频轨，每台物理摄像头一条音轨）。
- 按 `Ctrl+O` 或 **文件 -> 打开录像...** 可使用内置播放器以同步网格回放 MKV，支持双击聚焦单轨、切换音轨、按本机时区显示录制时间、`Space` 暂停、左/右方向键跳转 5 秒。

## 摄像头 SD 卡回放与导出

通过 **视图 -> 摄像头 SD 卡** 选择设备即可直接浏览和回放设备内置存储卡中的录像（支持 CW400、C400、C301、C701、CW500 双摄及国际版 CW300）。打开 SD 卡视图会先暂停实时网格，点击 **返回实时画面** 或按 `Esc` 自动恢复。

- 单击片段即可播放；按住 `Ctrl` 或 `Shift` 多选片段后，右键选择 **保存片段** 可将摄像头原始 MP4 文件下载到本地录像目录。
- 摄像头固件仅支持从片段精确起始秒开始播放，拖动进度条会自动跳至覆盖该时刻的片段开头；左/右方向键可切换整段。
- CW500 第二镜头按单段 MP4 文件拉取并本地解码播放，因此起播前会有短暂下载耗时。

## 窗口与首选项

- 单实例运行，重复启动会直接激活已有窗口。
- 无系统标题栏设计，菜单栏即标题栏，完整兼容 Windows 贴靠与 Windows 11 贴靠布局浮窗。
- 帮助窗口与运行日志窗口支持拖出主窗口边缘成为独立浮动窗口（归属主窗口，不遮挡操作并支持跨屏摆放）。
- **视图 -> 窗口置顶** 可将查看器固定在最前，登录前即生效并自动记忆。
- **文件 -> 首选项** 可随时调整界面语言（自动跟随系统 / English / 简体中文 / 自定义 `i18n-*.json` 语言包）、界面缩放、字体（支持内置 ProggyVector / ProggyClean 及 Windows 系统 `.ttf`/`.ttc` 字体）、字号、右键放大倍数、启动自动更新检查与录像保存目录。

### 自定义与扩展语言包

程序启动时会自动扫描可执行文件同目录以及 `%APPDATA%\XiaomiViewer\` 下的 `i18n-*.json` 文件（用户目录中的同代码语言包优先）。您可以复制 `i18n-zh-CN.json` 为例如 `i18n-zh-TW.json` 或 `i18n-ja-JP.json`，修改 `_meta.code` 与 `_meta.name` 即可在 **文件 -> 首选项 -> 界面语言** 中直接选用，无需重新编译。

## 从源码构建

需要 Visual Studio 2026（含 C++ 工具集）、Go 以及用于编译协议桥接 DLL 的 mingw-w64 工具链（x64 默认使用 WinLibs）：

```powershell
winget install --id GoLang.Go
winget install --id BrechtSanders.WinLibs.POSIX.UCRT
```

然后拉取依赖并编译：

```powershell
.\scripts\fetch-deps.ps1      # 拉取 Dear ImGui、nlohmann/json、ProggyVector、FFmpeg
.\scripts\build.ps1           # 配置并编译全部目标
.\scripts\build.ps1 -Package  # 同时在 dist\ 生成可分发压缩包
```

ARM64 交叉编译需通过 MSYS2 CLANG64 环境安装对应工具链，详见原项目脚本 `scripts/build-bridge.ps1` 与 `.github/workflows/ci.yml`。

运行测试：

```powershell
cd bridge; go test ./...          # Go 协议与分发逻辑测试
.\scripts\test-bridge-abi.ps1     # 桥接 DLL 的 C ABI 测试
.\scripts\check-metadata.ps1      # 二进制版本元数据一致性检查
.\scripts\build.ps1 -TestsOnly    # 硬件无关的原生 CTest 单元测试
```

## 工作原理

```text
XiaomiViewer.exe (MSVC C++)                 xmbridge.dll (Go)
  Dear ImGui + D3D11  ──── C ABI, JSON ────►  小米云端：登录、设备列表、MIoT
  libavcodec HEVC     ◄─── Annex-B 码流 ────  基于 CS2 P2P 的 MISS 协议
  D3D11 视频处理器                                   │
                                                     ▼
                                              局域网内的摄像头
```

## 已知限制

- 仅支持与电脑处于同一局域网子网的摄像头，不支持 VPN 或跨网段路由。
- 云台按固件固定步长步进移动；若米家 App 同时打开实时画面，摄像头可能会忽略本客户端的云台指令。
- SD 卡回放不支持暂停或片段内精确跳转（仅支持跳到对应片段开头）。
- 仅支持单向收听（单声道），暂不支持双向语音对讲。
- 旧款非 CS2（如 TUTK）传输协议的摄像头不受支持并会给出明确提示。

## 隐私说明

- 登录、获取设备列表与读写设置直接请求您所选地区的小米官方服务器，适用[小米隐私政策](https://privacy.mi.com/all/zh_CN)。
- 实时音视频数据仅在局域网内由摄像头直连本机。
- 无任何遥测与崩溃上报；启动后默认仅向 GitHub 查询发布元数据，未获确认不下载更新包，并可在首选项中关闭。
- 账号令牌仅通过 Windows DPAPI 加密存储在本地，录像仅保存至您指定的本地文件夹。

## 致谢与许可

- 原版项目：[lubos-hnanicek/xiaomi-camera-viewer](https://github.com/lubos-hnanicek/xiaomi-camera-viewer)
- 小米协议核心实现源自 Alexey Khit 的 [go2rtc](https://github.com/AlexxIT/go2rtc)（MIT 协议）
- 全部第三方依赖与许可信息请见 [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md)

本项目为独立开源项目，与小米公司无任何隶属、背书或官方支持关系。
