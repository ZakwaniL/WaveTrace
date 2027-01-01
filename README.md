# WaveTrace 波迹

WaveTrace 是一款面向嵌入式开发的桌面工具箱。你可以在同一个窗口收发设备报文、查看实时波形和姿态，也可以启动本机 MQTT 服务器、调试 HTTP 接口，把数据交给自己的程序做进一步分析。

**[最新版本 2.1.2](https://github.com/ZakwaniL/WaveTrace/releases/tag/v2.1.2)**　·　[使用指南](docs/guide.md)　·　[CLI 接口](docs/cli.md)　·　[更新日志](CHANGELOG.md)

WaveTrace 采用 [GNU GPL v3.0（GPL-3.0-only）](LICENSE) 开源，允许按协议商用、修改和再分发。第三方组件遵循各自的许可证。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/web-night.png">
  <img alt="WaveTrace 终端同时显示波形、三轴姿态、频谱和收发记录" src="docs/web-terminal-all.png">
</picture>

## 下载与安装

**从 2.0.x 升级**　保留连接参数、侧栏固定项和日志偏好，可继续打开原有工程与录制。若旧版提示 GitHub 请求次数已达上限，直接下载下方安装包即可。

**从 1.x 升级**　2.x 不导入 1.x 的配置、工程和录制。原文件保留在原处，请先[备份和导出数据](docs/release-2.0.0.md#升级前)。

| 平台 | 安装包 | 安装方式 |
| --- | --- | --- |
| Windows x64 | [Setup 安装程序](https://github.com/ZakwaniL/WaveTrace/releases/download/v2.1.2/WaveTrace-v2.1.2-windows-x64-Setup.exe) | 双击运行，按向导安装。需要 WebView2 运行时 |
| macOS 15 及以上，Apple 芯片 | [arm64 DMG](https://github.com/ZakwaniL/WaveTrace/releases/download/v2.1.2/WaveTrace-v2.1.2-macos-arm64.dmg) | 打开 DMG，把 WaveTrace 拖入“应用程序” |
| macOS 15 及以上，Intel 处理器 | [x86_64 DMG](https://github.com/ZakwaniL/WaveTrace/releases/download/v2.1.2/WaveTrace-v2.1.2-macos-x86_64.dmg) | 在“关于本机”确认处理器类型后下载 |

Mac 应用采用本地签名，未经 Apple 公证，首次打开可能收到系统提示。应用内可[检查更新](docs/guide.md#检查更新)，下载时会匹配系统和处理器架构。

## 2.1.2 更新

本次修复 FreeRTOS 计时与事件统计、姿态解算、JustFloat 解码、回放通道和元件库转换。可直接打开 2.1.1 的工程和录制。使用 FreeRTOS 时，请同步更新采集库并重新编译固件。详见[更新日志](CHANGELOG.md#212)。

## 2.1.0 新功能

**FreeRTOS 调试** 已加入工具箱。将[采集库](integrations/freertos/README.md)接入固件，通过串口或本机 RTT / SWO 数据流采集任务切换和内核快照。在同一页查看调度时间线、任务 CPU 占用、栈余量、堆趋势和内核对象，或打开 `.wtrt` 录制复查异常。

[STM32 串口移植](integrations/freertos/ports/stm32-hal/README.md) · [接入与回放](docs/guide.md#freertos-调试) · [命令行操作](docs/cli.md#freertos-调试)

**[元件预览](docs/guide.md#元件库)**　在元件库中点击行末的眼睛图标，核对原理图引脚和 PCB 焊盘，或切换 STEP、OBJ 查看 3D 模型。在「本地库 → 打开 STEP」中可直接离线预览 `.step` 和 `.stp` 文件，无需立创料号或配套 OBJ。

## 检查更新

WaveTrace 优先读取 GitHub Releases 上的 [update.json](https://github.com/ZakwaniL/WaveTrace/releases/latest/download/update.json)，正常检查无需调用 GitHub API。成功结果缓存 5 分钟。API 限流期间仍可检查清单或打开发布页。

安装包下载后会校验大小和 SHA-256，确认后才运行。[检查更新](docs/guide.md#检查更新) · [更新日志](CHANGELOG.md#212)

## 工具箱速览

按 **Ctrl+K**（macOS 为 **⌘K**）搜索工具或功能，回车直接打开。搜索「485」进入串口速率，搜索「从站模拟」进入 Modbus 从站。点击图钉可将常用子页直接固定到侧栏。

- **Modbus 主从联调**　开两个窗口即可测试 TCP 读写。连接串口后可以模拟 RTU 从站，按站号对照响应时间、超时和轮询周期。
- **波形与定位**　主机接收时间、设备时间戳、固定采样率可选。连续捕获保留最近 8 次快照，支持从解码异常定位到原始报文。
- **长时间录制**　WTR 按大小或时间分卷，支持按毫秒跳转、跨卷回放和片段导出。
- **HTTP 自动化**　命令行可先用 `http collection --dry-run` 检查集合，再执行并获取逐条断言。界面和命令行都能指定关键请求，失败后停止后续写入。

工具箱把 29 项工具分成 6 组，另有 11 个子页可单独固定。ELF / MAP 分析、STM32 烧录和 RTT / SWO 日志各有独立入口。截图使用离线演示数据。

| 想做什么 | 在工具箱打开 |
| --- | --- |
| 检查设备断线和恢复后的消息 | **MQTT** 支持遗嘱、自动重连、会话策略和当前窗口的发布模板 |
| 给开发板提供升级文件 | [OTA 升级模拟](docs/guide.md#ota-升级模拟) 生成版本清单，支持 SHA-256、断点续传、限速及模拟失败 |
| 测试设备所在网络 | [带宽测试和网络诊断](docs/guide.md#带宽测试与网络诊断) 提供本机与局域网测速、网卡信息、DNS、Ping 和 TCP 连通性检查 |
| 把设备报文发给另一个程序 | [转换与转发](docs/guide.md#转换与转发) 将当前通道接到 TCP、UDP 或 MQTT，可以按行拆分、转换格式、双向转发 |
| 处理报文内容 | [数据处理](docs/guide.md#文本与时间工具) 包括 Base64 和 URL 编解码、时间戳转换、正则分组和替换预览 |

| [OTA 升级模拟](docs/guide.md#ota-升级模拟) | [局域网带宽测试](docs/guide.md#带宽测试与网络诊断) |
| --- | --- |
| ![OTA 固件版本、校验值和下载请求](docs/web-ota.png) | ![双向传输时的上下行速率曲线](docs/web-bandwidth.png) |
| [通信数据转换与转发](docs/guide.md#转换与转发) | [网络诊断](docs/guide.md#带宽测试与网络诊断) |
| ![通信转发的方向、格式与计数](docs/web-relay.png) | ![网络接口和诊断结果](docs/web-netdiag.png) |

**数据处理界面**　[编码解码](docs/web-codec.png) · [时间戳转换](docs/web-timestamp.png) · [正则调试](docs/web-regex.png)

### 回看更新

检测到升级后，WaveTrace 会显示一次更新说明。点击左上角 **关于 → 本次更新** 可离线回看。内容较长时，只需滚动正文，标题和关闭按钮始终可见。

## 接口与消息调试

### HTTP 接口调试

从 **工具箱 → 通信调试 → HTTP 调试** 进入，也可以在工具箱搜索 Postman。选择方法、输入地址，按 **Ctrl+Enter** 发送。上方编辑请求，下方查看状态码、耗时、大小、响应头和正文。两块区域可以拖动分隔条调整高度，也能单独放大。

![HTTP 调试中上传校准文件与文本参数，并查看设备返回的 JSON](docs/web-http.png)

- **请求**　支持 GET、POST、PUT、PATCH、DELETE、HEAD 和 OPTIONS。可配置查询参数、请求头、Basic 或 Bearer 认证、变量、超时和重定向。
- **上传**　在 **请求体** 中选择 JSON、纯文本、URL 编码表单或 multipart。文件和文本可以混排，多个文件可以共用同一字段名。单文件最多 16 MiB，文本总计最多 1 MiB，文件与文本合计最多 32 MiB。
- **响应**　支持 JSON 美化、原文、搜索、复制和另存。美化时保留长整数和重复字段。普通请求最多预览 8 MiB。
- **下载**　大文件直接点「发送」旁的 **下载**，先选保存位置。最多支持 4 GiB，响应为空、失败或取消时保留原文件。下载会发起一次新请求，写入磁盘时跳过响应后脚本。
- **复用**　可收藏常用请求，导入或导出 Postman Collection v2.1，也可粘贴或复制 cURL。历史仅保留本窗口最近 40 次请求。文件在选择时读入，修改后请重选。
- **脚本**　在 **脚本** 中编写请求前和响应后 JavaScript，勾选启用。可以生成变量、更新请求头、从响应提取字段，用 `pm.test` 和 `pm.expect` 检查结果。点响应区的 **测试** 查看每一项是否通过。

只支持部分 Postman 脚本接口，每段限时 2 秒。导入或重新载入的脚本默认关闭，附件须重新选择。脚本按原文保存，分享前请检查代码和正文中的密钥。[查看脚本与上传说明](docs/guide.md#请求脚本与响应测试) · [查看测试结果界面](docs/web-http-tests.png)

### MQTT 三种协议版本

在 **工具箱 → MQTT → MQTT 客户端** 选择 **3.1、3.1.1 或 5.0**。新配置默认使用 3.1.1，切换版本前请断开连接。客户端支持 TCP、TLS、多主题订阅、QoS 0/1/2、Retain、文本、JSON 和 HEX。

| [客户端](docs/guide.md#mqtt-客户端与本机服务器) | [本机服务器](docs/guide.md#在本机启动-mqtt-服务器) |
| --- | --- |
| ![MQTT 客户端、协议版本和消息记录](docs/web-mqtt.png) | ![MQTT 本机服务器的监听设置和连接日志](docs/web-mqtt-server.png) |

在[连接设置](docs/web-mqtt-settings.png)中可配置遗嘱、会话策略、连接超时和自动重连。异常断线后会按递增间隔重试。常用发布内容可保存为当前窗口的消息模板，最多 20 条。

没有外部服务器时，切换到 **本机服务器**，启动后点 **连接本机**。订阅自己的主题，等订阅成功后向同一主题发布。要检查两个客户端能否互发，用顶栏的 **＋** 再开一个窗口，分别配置不同的 Client ID。[双端联调步骤](docs/guide.md#两个客户端互发)

## 串口和设备调试

1. 在 **终端 → 串口设置** 选择端口和波特率，连接后检查原始收发记录。可切换文本、HEX、DEC，选择是否显示时间。
2. 双击收到的报文选择 **协议预览**，或在解析设置里粘贴一条实际收到的指令。可以提取文本字段，也能配置二进制帧的偏移、字节序和校验。[解析一条接收指令](docs/guide.md#解析一条接收指令)
3. 点击 **波形、姿态、频谱** 展开对应面板。多图初始等宽，可拖动参考线测量差值，点击采样点定位原始报文。需要完整保留数据时先开始录制。
4. 常用工具可以点图钉固定到左侧，再上下拖动排序。侧栏收起后保留图标。[查看工具箱](docs/web-catalog.png)

| 任务 | 工具和入口 |
| --- | --- |
| 连接其他设备 | [TCP、UDP、蓝牙 BLE](docs/guide.md#tcpudp-与蓝牙调试)、CAN / CAN FD、USB HID |
| 测量总线速度 | [估算传输周期](docs/guide.md#串口速率与-rs-485-轮询)后，用[实际测速](docs/guide.md#实际测速)核对吞吐量、串口占用和应答时间 |
| 排查协议问题 | Modbus RTU / ASCII / TCP、CRC、LRC、大小端、位域与浮点转换 |
| 准备硬件资源 | [元件库](docs/guide.md#元件库)、[点阵字库](docs/guide.md#串口与点阵字库)、固件转换与合并、ELF / MAP 分析 |
| 复查现场记录 | [录制回放](docs/guide.md#打开已有录制)、曲线对比、时间标记、CSV 与 PNG 导出 |

## 命令行与本机共享

Windows 使用安装目录下的 `WaveTrace-cli.exe`，macOS 使用应用包内的 `WaveTrace-cli`。先运行 `list` 查询窗口。多个窗口同时打开时，在命令前加 `-w 窗口ID`。业务命令返回 JSON。

| 命令 | 用途 |
| --- | --- |
| `tools` / `settings http` | 列出工具或查看 HTTP 编辑器状态，不返回认证信息和正文 |
| `speed start` / `speed status` / `speed stop` | 开始、查询或停止当前连接的被动测速 |
| `logic run -` | 从标准输入读取含 CSV 采样内容的 JSON，解码 UART、I²C 或 SPI |
| `open http` / `http status` | 打开 HTTP 页面或查询请求状态 |
| `ota status` / `bandwidth status` / `netdiag status` / `relay status` | 查询升级服务、测速、网络诊断和转发状态 |
| `codec run -` / `timestamp run -` / `regex run -` | 从标准输入读取 JSON 并返回转换或匹配结果 |
| `http send -` | 从标准输入读取 JSON，发送带请求体、认证或附件的请求 |
| `http run -` | 显式运行标准输入中的请求前脚本和响应测试，读取返回的 `tests` |
| `mqtt version 3.1` / `mqtt status` | 切换协议或检查连接、版本和订阅 |
| `mqtt check` | 对照本机窗口的发布主题与订阅关系，不发送探测消息 |

命令行附件使用文件名和 Base64 内容，单次标准输入总计最多 512 KiB。完整字段、权限和错误处理见 [CLI 文档](docs/cli.md)。命令行默认允许本机操作，可按 **F1** 改为只读或关闭。

要让其他程序连续接收数据，点击顶栏 **共享**，选择原始数据、解析结果或两者，通过本机 WebSocket 订阅。[支持的数据源和消息格式](docs/guide.md#本机数据共享)

首次启动时可选择是否在本机保留最近 7 天的[操作日志](docs/guide.md#操作日志)，默认关闭。之后可在 **关于** 中更改。

## 从源码构建

Windows 和 macOS 首次配置时，CMake 会下载并校验 [occt-import-js 0.0.23](https://github.com/kovacsv/occt-import-js/tree/c2148e54b456b571238d35cac037d304053d64b2)，将 Open CASCADE Technology 解析器嵌入应用。离线配置可指定 `-DWAVETRACE_OCCT_ARCHIVE=/path/to/occt-import-js-0.0.23.tgz`，使用[原始压缩包](https://registry.npmjs.org/occt-import-js/-/occt-import-js-0.0.23.tgz)。无需安装 Node.js。

**Windows**　在 MSYS2 的 UCRT64 终端安装依赖。

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base,qt6-serialport,qt6-serialbus,qt6-connectivity,qt6-mqtt,qt6-websockets,mosquitto,hidapi,nsis}
```

在仓库根目录运行 `.\Build-UCRT64.cmd`，编译后的程序位于 `dist\WaveTrace-2.1.2\WaveTrace.exe`。运行 `.\Build-Setup.cmd` 可生成 `dist\WaveTrace-v2.1.2-windows-x64-Setup.exe`。运行需要 [WebView2](https://developer.microsoft.com/microsoft-edge/webview2/)。

**macOS**　使用 Xcode、CMake、Ninja、Qt 6.10.2 和同版本 Qt MQTT，配置 `-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0`。Apple 芯片用 Homebrew 安装 HIDAPI 和 Mosquitto，Intel 依赖由[构建脚本](installer/mac/dependencies.sh)编译。完整命令见 [macOS 构建流程](.github/workflows/macos.yml)。Mac 版使用系统 WebKit，元件库支持 KiCad 和 Cadence 导入文件，Altium 导出与 SPB 制库需要 Windows。
