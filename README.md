# WaveTrace 波迹

面向 Windows x64 的嵌入式开发工作台。把开发板发来的数据画成波形，单击异常点就能找到对应报文。录下原始数据和解析规则后，断开设备也能回放排查。

**[下载 WaveTrace 1.1.0 · Windows x64 安装程序](https://github.com/ZakwaniL/WaveTrace/releases/download/v1.1.0/WaveTrace-v1.1.0-windows-x64-Setup.exe)**　·　[发布记录](https://github.com/ZakwaniL/WaveTrace/releases)　·　[快速开始](#快速开始)　·　[功能索引](#功能索引)　·　[开发与构建](#开发与构建)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/web-night.png">
  <img alt="WaveTrace 1.1.0 工作台，实时波形与三轴姿态并排，下方为数据终端" src="docs/web-workbench.png">
</picture>

## 1.1.0 新功能

| 功能 | 从哪里开始 |
| --- | --- |
| [MQTT 客户端](#mqtt-客户端) | 在左侧打开 **MQTT**，连接服务器、订阅多个主题，按主题或内容筛选消息。支持 MQTT 3.1.1、5.0 和 TLS |
| [实时波形](docs/web-trace.png) | 打开 **分轨**，让不同量程的通道各用一条纵轴。暂停后，将指针放在异常处滚动缩放 |
| [点阵字库](docs/web-tools.png) | 在 **工具箱 → 点阵字库** 选择中文、ASCII 或 OLED 预设，手绘修改像素，用取模演示核对扫描方向与位序 |
| [界面交互](docs/web-night.png) | 按钮按下时有反馈，侧栏和终端格式切换时选中标记随之滑动。顶栏 **外观** 可切换晴空、深海主题或关闭动效 |

## 快速开始

下载并双击 `WaveTrace-v1.1.0-windows-x64-Setup.exe`，跟随中文向导选择安装位置。默认安装在当前用户的 `%LOCALAPPDATA%\Programs\WaveTrace`，无需管理员权限。完成时可勾选创建桌面快捷方式，之后也可从开始菜单启动。卸载请打开 Windows 设置中的 **应用 → 已安装的应用**。

运行需要 [Microsoft Edge WebView2 运行时](https://developer.microsoft.com/microsoft-edge/webview2/)，无需另装 Qt 或 Node.js。

### 没有开发板时

打开 **回放 → 电压跌落样例**，在联动终端双击第 44 帧，选择 **协议预览**。在原始帧 `AA 55 04 2B DC 0A 01 E3 B1` 中，`2B` 是设备序号 43，`DC 0A` 按小端解析为 2780 mV，状态位 0 表示欠压。退出回放后即可连接设备。

### 接入串口设备

1. 在工作台右下角选择解析协议，按 `Ctrl+B` 打开连接设置，选中串口并核对波特率、数据位、校验位和停止位，再点 **连接串口**。
2. 让设备发送以换行符结尾的 `CH1=1.25,CH2=2.4`。选择 **文本遥测** 后，两个通道会出现在波形区。单击采样点定位报文，拖动回看，双击回到实时。
3. 在终端确认编码、行尾和内容，按 `Ctrl+Enter` 发送。点击 **高级** 可使用历史、收藏、循环发送和 BIN 文件。
4. 按 `Ctrl+R` 选择文件并开始录制，再按一次停止。按 `Ctrl+O` 打开配置或回放记录。WTR 会保存录制开始时的协议设置。

点击顶栏的配置名称可打开本机配置。程序会在正常退出时保存设置，多个窗口以最后关闭的窗口为准。按 `F1` 查看更多快捷键。

### 更多界面

| [MQTT 客户端](docs/web-mqtt.png) | [点阵字库](docs/web-tools.png) |
| --- | --- |
| ![MQTT 订阅与消息编辑器](docs/web-mqtt.png) | ![点阵编辑与取模演示](docs/web-tools.png) |

[晴空主题](docs/web-workbench.png) · [深海主题](docs/web-night.png) · [信号分析](docs/web-trace.png) · [三轴姿态](docs/web-axes.png) · [仪表盘](docs/web-dashboard.png) · [工具索引](docs/web-catalog.png)

## 检查更新

点击左上角版本号即可手动检查更新。默认在启动时每天最多自动检查一次，可在面板中关闭。程序只向本仓库的 GitHub Releases 查询正式版，不会上传设备、配置或录制数据。

发现新版本时，点击 **下载安装包** 并选择保存目录。程序会校验大小和 SHA-256，只有校验成功后才显示 **运行安装程序**。请先停止采集和录制，保存数据，打开安装向导后退出 WaveTrace，再继续安装。

## MQTT 客户端

点击左侧的 [**MQTT**](docs/web-mqtt.png)，选择 **配置并连接**。填写主机名或 IP、端口、用户名与密码。支持 MQTT 3.1.1 和 5.0，TCP 默认端口为 1883，TLS 默认端口为 8883。Client ID 留空时自动生成。密码仅用于当前连接。每个窗口使用一个独立的数据源，并行调试时用右上角的加号新建窗口。

在 **订阅主题** 旁点击加号，为每个主题选 QoS 0、1 或 2。支持单层通配符 `+` 与末级通配符 `#`。点击订阅项筛选消息，点击 **全部消息** 解除筛选。中间的消息列表支持按收发方向、主题或内容搜索，也可用 HEX 查看二进制。点击 **载入** 只填入编辑器，确定内容后再按 Ctrl+Enter 发布。

编辑器支持文本、JSON 与 HEX，单条可发送 1 至 32768 字节。Retain 仅用于编辑器中勾选的发布。在线编辑发布主题或 QoS 不会改变终端和自动化的默认发送目标。消息区最多预览 500 条、共 4 MiB，每条最多显示 32 KiB。需要完整记录时请先启动 WTR 录制。

## 串口与点阵字库

**串口波特率**　默认 `115200` bps。快捷连接和详细设置共用 10 档预设。

`2400` · `4800` · `9600` · `19200` · `38400` · `57600` · `115200` · `230400` · `460800` · `921600`

也可以直接输入自定义速率（50 至 4000000 bps 的整数）。实际支持范围取决于设备和驱动。修改前请先断开连接。

**点阵手绘**在“工具箱 → 点阵字库”中使用。左键逐格绘制，右键擦除，滚轮缩放，按住 Shift 拖动平移。快速拖动会补齐途经的格子，移出字模后再进入会从新位置起笔。每次松手提交一笔，可整笔撤销或重做。

**取模演示**在“工具箱 → 点阵字库”的编辑画布右侧。首次打开时文本框和字模画布留空，独立的 [16 × 16 点阵](docs/web-tools.png) 按实际打包顺序自动循环，橙色标出当前点。点击 **序号** 可以同时查看 32 个字节的位置和箭头，用暂停和重播按钮控制演示。编辑文字或手绘不会改动演示尺寸，演示也不会写入导出数据。

预设支持中文点阵、ASCII 半宽、OLED 8 点分页和逐列高位先。高位先时首点对应 D7，低位先时首点对应 D0。阴码用 1 表示亮点，阳码用 0 表示亮点。每组不足 8 点时以背景补齐。RGB565 图片逐行输出，每个像素占 2 字节，此时隐藏单色取模演示。单色与 RGB565 互转会重建画布，切换前请先导出手绘改动。

| 扫描方式 | 取点顺序 |
| --- | --- |
| 逐列 | 从上到下读完一列，再向右换列 |
| 逐行 | 从左到右读完一行，再向下换行 |
| 列行 | 纵向取 8 点后向右换列，读完一页再下移 8 行 |
| 行列 | 横向取 8 点后向下换行，读完一组再右移 8 列 |

## 功能索引

| 入口 | 实现范围 |
| --- | --- |
| 本机配置 | 可自定义名称、恢复默认、导入配置或从“最近导入”中选择文件。点顶栏的“＋”开启独立窗口，可同时调试多个设备 |
| 连接设置 | 串口、TCP 客户端与单连接服务端、IPv4 UDP、MQTT、CAN / CAN FD、USB HID、已配对 BLE |
| 协议调试 | 文本键值、逗号数字、JSON、JustFloat、文本模板、二进制字段表、CRC/LRC、Modbus RTU / ASCII / TCP 组帧与解析、寄存器读取与轮询 |
| 信号分析 | 最多 16 通道、双游标、统计、触发、运算、录制曲线对比、CSV 与 PNG 导出、三维姿态、FFT、仪表盘 |
| 录制与回放 | 模式快照、播放速度、前后单步、拖动定位、标记、事件区间导出。回放断开设备并禁止工作台发送 |
| 工具箱 | 大小端、进制、位域、浮点、PWM、UART、ADC、电阻、RGB565、文字和图片取模、手绘、批量字库、固件转换、合并、差异、ELF/MAP、烧录与总线分析 |
| 自动化测试 | 收发步骤、回包匹配、字段断言、延时、有限重试、自动应答、批量运行、工位和序列号、CSV 报告 |

**终端和波形联动**　在[工作台](docs/web-workbench.png)单击采样点可定位来源报文，选择已解析的报文可反查波形。信号分析页面提供“联动终端”。分轨显示时，各通道独立缩放纵轴。暂停后滚轮围绕指针位置缩放，时间窗口可选 1 到 120 秒。波形视图最多保留最近 120 秒内的 12000 个采样点。切换协议会重置波形与姿态，保留终端记录。暂停显示不停止录制。点击垃圾桶只清空终端预览，按 Ctrl+Shift+L 可确认清空会话数据和实时标记。

**协议输入**　文本遥测可用 `CH1=1.25,CH2=2.4` 或 `1.25,2.4`，行末加 LF 或 CRLF。六轴传感器可上报 `ax=0,ay=0,az=1,gx=0,gy=0,gz=10`。用自定义二进制协议时，先载入一帧样例核对长度、字段偏移、大小端、比例和校验范围。

**仪表盘与产测**　可绑定指针表、数值、进度条、状态灯、命令按钮和参数滑块。滑块命令可用 `SET={value}`。测试页面提供回显与电源监测示例，运行前请确认设备支持对应指令，核对回包格式和预期值。

## 文件和设备

- 在 **本机配置 → 导入配置** 中可打开 `.wtp`。导入连接参数、解析规则、命令、显示设置和自动化步骤后，改动不会写回原文件。导入不会连接设备或自动发送，程序也不会记住 MQTT 密码。
- `.wtr` 是逐行 JSON 录制。原始 RX/TX 字节以 Base64 保存，包含主机毫秒时间、来源备注、协议快照和标记。分享给同事前请检查录制中的真实载荷。
- 原始收发 CSV 的列为 `unix_ms,direction,bytes,hex`，按文件顺序回放，同毫秒记录也保留。波形导出的数值 CSV 用于曲线对比。BIN 只记录 RX，无真实时序，打开时需指定模拟速率。回放单文件上限 256 MiB 或 150 万事件。
- Windows BLE 使用原生 GATT，先在系统中配对并刷新设备，再填写服务与通知、写入特征 UUID。CAN 取决于已安装的厂商驱动和 Qt 插件。HID 需要对应的报告编号及长度。
- “总线分析”支持 I²C 和 SPI 的数字采样 CSV 导入，以及 CAN 的 DBC 整数信号和基础复用解码。CAN 输入可使用 candump 或带 CAN ID 的 WTR 文件。I²C 和 SPI 需要外部采样设备。
- 烧录目前支持 STM32CubeProgrammer CLI 和 ST-LINK 的 SWD/JTAG，需先识别目标，预览、确认后才写入并校验。RTT/SWO 日志需本机探针 TCP 服务。定位源文件需带调试信息的 ELF 和匹配的 addr2line。
- 这是 Windows x64 构建。实物串口、CAN、USB HID、BLE 和探针读写需要结合目标硬件确认。本项目的离屏自检不会向这些目标写入。

## 开发与构建

程序使用 C++17 和 Qt 6 处理设备通信、解码与录制，校验库使用 C11。HTML、CSS 和 JavaScript 编译进 Qt 资源，由 WebView2 显示。

在 Windows x64 上使用 MSYS2 UCRT64 的 GCC、G++、GDB、CMake、Ninja 和 Qt 6。先在 UCRT64 终端安装依赖。

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,gdb,cmake,ninja,qt6-base,qt6-serialport,qt6-serialbus,qt6-connectivity,qt6-mqtt,hidapi,nsis}
```

将所用 UCRT64 的 `bin` 目录加入 PATH，确保 `cmake`、`gcc`、`g++` 和 `gdb` 指向同一套工具。用 VS Code 打开包含 `CMakeLists.txt` 和 `.vscode` 的源码根目录，安装 C/C++ 和 CMake Tools 扩展。

在源码根目录运行 `.\Build-UCRT64.cmd`。脚本默认从 `D:\Envi\msys64\ucrt64` 选择工具链，在当前进程设置路径，编译和测试成功后生成 `dist/WaveTrace-1.1.0/`。其他安装位置可作为第一个参数传入，例如 `.\Build-UCRT64.cmd C:\msys64\ucrt64`。

**界面回归测试**　装有 Playwright 和 Chromium 时，执行 `node tests/web-ui.cjs`。也可通过 `PLAYWRIGHT_CHROMIUM_EXECUTABLE_PATH` 指定本机 Chrome。日常运行无需 Node.js。

- 按 `Ctrl+Shift+B` 构建 Release，程序生成在 `build/native/WaveTrace.exe`。
- 选择 `WaveTrace 1.1.0 (Release)`，按 `Ctrl+F5` 编译并运行。
- 选择 `WaveTrace 1.1.0 (Debug)`，在源码中设置断点，按 `F5` 启动 GDB。调试版单独生成在 `build/debug/`。

使用 Qt Creator 时，打开 [CMakeLists.txt](CMakeLists.txt)，选择 [native-windows 或 native-windows-debug 预设](CMakePresets.json)。修改 `frontend/` 后需重新构建。重新链接前请退出正在使用该构建目录的程序。

也可以在源码根目录用 PowerShell 构建、测试并生成发布目录。

```powershell
cmake --preset native-windows
cmake --build --preset native-windows
ctest --preset native-windows
cmake --install build/native --prefix dist
```

最后一步会把程序、Qt 运行库、插件、WebView2 加载器和第三方声明收集到 `dist/WaveTrace-1.1.0/`。

### 构建 Windows 安装程序

在源码根目录运行 `.\Build-Setup.cmd`，或传入 UCRT64 根目录，例如 `.\Build-Setup.cmd C:\msys64\ucrt64`。脚本先编译、运行原生自检并收集运行库，再用 NSIS 生成 `dist/WaveTrace-v1.1.0-windows-x64-Setup.exe` 并输出 SHA-256。

更新检查使用 GitHub 最新正式版的版本标签、安装程序文件名、文件大小及 SHA-256 摘要。发布时请保持标签与安装程序内的版本一致，安装程序大小不超过 256 MiB。

自检覆盖解析与校验、字模和固件、分析和自动化、工程版本校验、录制回放、设备隔离及本机 TCP/UDP/MQTT 回环。另有加速生成的 90,000 帧测试序列，时间戳覆盖一小时，用来核对顺序、数据量与校验。实际硬件长时间运行需另测。第三方运行库声明在随包的 `licenses` 和 `THIRD-PARTY-NOTICES.txt` 中。

在 Windows 中运行 `WaveTrace.exe --screens <目录>` 可在隔离的离线环境中导出 8 张工作台截图。该命令按固定文件名写入，建议使用单独的目录。运行时需要 WebView2，无需连接开发板。

## 源码布局

从 [main.cpp](native/main.cpp) 进入应用。[native/CMakeLists.txt](native/CMakeLists.txt) 显式列出每个模块的编译单元，公共编译选项和依赖放在根目录的 CMakeLists.txt。

| 目录 | 职责 |
| --- | --- |
| [app](native/app/) | 窗口装配、会话导航和消息绑定。终端、本机配置、数据流和回放各有独立实现文件 |
| [frontend](frontend/) | app 处理视图切换，mqtt 管理主题订阅与消息编辑，motion 管理侧栏、页签与按钮的交互动效，designs 管理外观，studio 负责工具索引，forms 更新表单，canvas 和 calculators 绘制仪器 |
| [web](native/web/) | WebView2 宿主、表单与画布模型、嵌套弹窗和会话消息。只接受当前视图内有效控件的操作 |
| [transport](native/transport/) | 设备连接与生命周期、数据收发、Windows 蓝牙后端 |
| [session](native/session/) | 字节编码、事件模型、异步录制、录制文件读取和格式校验 |
| [protocol](native/protocol/) | 流式分帧、Modbus、C 校验库、协议编辑器和校验界面 |
| [analysis](native/analysis/) | 采样历史、波形、频谱、三维姿态、仪表盘 |
| [tools](native/tools/) | 字节和计算工具、字模、固件、调试、逻辑分析和 DBC 解码 |
| [automation](native/automation/) | 用例步骤、响应匹配、自动应答、测试报告 |
| [tests](native/tests/) | 工作台集成、通信回环、文件读写和版本校验测试。模块内部的自检随模块维护 |

**维护约定**　新增功能放入对应目录，并在模块清单登记源文件。跨模块引用使用从 `native/` 开始的路径，模块内部共享细节放在私有头文件中。按 [格式配置](native/.clang-format) 统一排版。注释说明数据单位、线程归属、协议约束和异常处理原因。

**数据流**　设备和回放统一进入 `Workbench::ingest`。原始批次先写入录制队列，再由协议层解出零到多帧。波形点按会话内帧号关联原始数据。所有自动发送请求都需要经过 `Workbench::dispatch` 的连接和回放状态检查。

工作台按 100 毫秒批量更新，实时预览过载时会显示跳过条数。终端预览每条前 256 字节，双击可查看完整报文。工作台波形最多保留 120 秒或 12000 个点，需要完整数据请先开启 WTR 录制。姿态预览支持标准 IMU 名称与常用别名，默认加速度为 g、角速度为度每秒。自定义字段、单位和滤波参数请进入 **信号分析 → 三维姿态**。
