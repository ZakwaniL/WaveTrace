# WaveTrace 波迹 1.0.0 · 嵌入式开发工作台

Windows x64 桌面程序。C++17 和 Qt 6 负责设备通信、解码、录制和工具逻辑，校验库使用 C11。主工作台以 HTML、CSS 和原生 JavaScript 编写，通过 WebView2 在窗口内显示。所有页面都编进程序，不需要 Node.js 或本地 HTTP 服务。默认不连接物理设备。

![未连接设备时的波形、XYZ 坐标轴和终端](docs/web-workbench.png)

点击窗口右上角的 [**外观**](docs/web-designs.png) 可以在晴空和深海之间切换。切换保留当前连接、采样、游标和姿态参考，选择自动保存在本机。

| 外观 | 配色与用途 |
| --- | --- |
| [晴空](docs/web-workbench.png) | 默认蓝白侧栏，波形与姿态并排，底部查看报文 |
| [深海](docs/web-night.png) | 深色背景与高对比曲线，适合低光环境 |

[串口设置](docs/web-baud.png) · [实时波形](docs/web-trace.png) · [固定参考轴](docs/web-reference.png) · [三轴姿态](docs/web-axes.png) · [仪表盘](docs/web-dashboard.png) · [工具索引](docs/web-catalog.png) · [点阵字库](docs/web-tools.png)

## 快速开始

1. 从 [GitHub Releases](https://github.com/ZakwaniL/WaveTrace/releases/latest) 下载名称以 `-windows-x64.zip` 结尾的文件，完整解压后双击 `WaveTrace.exe`。保留同目录的 DLL、plugins、licenses 和 qt.conf。
2. 接入开发板，点击 **连接设备**，选择实际串口并核对波特率等参数，再点 **连接串口**。程序不会自动连接设备。
3. 收到可解析的数据后，在波形区滚轮缩放，拖动回看，单击采样点定位报文，双击恢复实时。姿态图的彩色轴随姿态和视角变化，虚线标记的 X₀、Y₀ 和 Z₀ 始终固定。双击可复位视角。核对目标和命令后按 Ctrl+Enter 发送。
4. 正常关闭窗口时，程序会记住当前配置。多窗口以最后关闭的窗口为准。按 Ctrl+O 可打开配置或录制文件。

全部工具在窗口内由 HTML、CSS 和 JavaScript 渲染。需要 Microsoft Edge WebView2 运行时，文件选择和保存沿用系统对话框。点击 **连接设备 → 更多连接方式** 可配置网络、总线和蓝牙。点击终端下方的 **高级** 可使用历史、收藏、循环发送和 BIN 文件。按 F1 查看快捷键。

**回放示例**　选择 **回放 → 电压跌落样例**。波形定位到设备序号 43，原始帧为 `AA 55 04 2B DC 0A 01 E3 B1`。其中 `DC 0A` 表示小端 2780 mV，状态位 0 表示欠压。在联动终端双击第 44 帧，点“协议预览”查看解析结果。

![电压跌落回放和终端联动](docs/web-replay.png)

## 检查更新

点击左上角版本号即可手动检查更新。默认在启动时每天最多自动检查一次，可在面板中关闭。程序只向本仓库的 GitHub Releases 查询正式版，不会上传设备、配置或录制数据。

发现新版时，点击“下载并安装”，选择一个可写目录。程序会校验下载大小和 SHA-256，再将新版解压到独立的版本目录。安装完成后可打开目录或启动新版。旧版继续运行，已有目录不会被覆盖。请先停止采集和录制、断开串口，再用新版连接同一设备。

## 串口与点阵字库

**串口波特率**默认使用 115200 bps。快捷连接和详细设置共用同一组预设。可以点常用值、展开下拉列表，或输入 50 至 4000000 的整数。实际支持范围取决于设备和驱动。修改前请先断开连接。

**点阵手绘**在“工具箱 → 点阵字库”中使用。左键逐格绘制，右键擦除，滚轮缩放，按住 Shift 拖动平移。快速拖动会补齐途经的格子，移出字模后再进入会从新位置起笔。每次松手提交一笔，可整笔撤销或重做。

**取模演示**在“工具箱 → 点阵字库”的编辑画布右侧。首次打开时文本框和字模画布留空，独立的 [16 × 16 点阵](docs/web-tools.png) 按实际打包顺序自动循环，橙色标出当前点。点[“序号”](docs/web-scan-order.png)可以同时查看 32 个字节的位置和箭头，用暂停和重播按钮控制演示。编辑文字或手绘不会改动演示尺寸，演示也不会写入导出数据。

动画按每个字节的 D0 到 D7 显示点位。勾选“高位在前”后，顶端或最左端的点对应 D7，每组 8 个点的演示方向随之反转。阳码改变输出的位值，取点顺序保持不变。RGB565 图片逐行输出，每个像素占 2 字节，此时隐藏单色取模演示。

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
| 调试 | 串口、TCP 客户端与单连接服务端、IPv4 UDP、MQTT、CAN / CAN FD、USB HID、已配对 BLE |
| 协议 | 文本键值、逗号数字、JSON、JustFloat、文本模板、二进制字段表、CRC/LRC、Modbus RTU / ASCII / TCP 组帧与解析、寄存器读取与轮询 |
| 分析 | 最多 16 通道、双游标、统计、触发、运算、录制曲线对比、CSV 与 PNG 导出、三维姿态、FFT、仪表盘 |
| 回放 | 模式快照、播放速度、前后单步、拖动定位、标记、事件区间导出。回放断开设备并禁止工作台发送 |
| 工具箱 | 大小端、进制、位域、浮点、PWM、UART、ADC、电阻、RGB565、文字和图片取模、手绘、批量字库、固件转换、合并、差异、ELF/MAP、烧录与总线分析 |
| 测试 | 收发步骤、回包匹配、字段断言、延时、有限重试、自动应答、批量运行、工位和序列号、CSV 报告 |

**终端和波形联动**。点击“分析 → 联动终端”，单击波形点可定位其来源，选中列表中的已解析帧可反查波形。终端的“原始批次”显示传输层的分包方式。波形保留最近 120 秒或 12 万帧，终端缓存最近 4000 条。暂停显示不停止录制。点击垃圾桶只清空终端预览，按 Ctrl+Shift+L 可确认清空会话数据。

**协议输入**。文本遥测可用 `CH1=1.25,CH2=2.4` 或 `1.25,2.4`，行末加 LF 或 CRLF。六轴传感器可上报 `ax=0,ay=0,az=1,gx=0,gy=0,gz=10`。用自定义二进制协议时，先载入一帧样例核对长度、字段偏移、大小端、比例和校验范围。

**仪表盘与产测**。可绑定指针表、数值、进度条、状态灯、命令按钮和参数滑块。滑块命令可用 `SET={value}`。测试页面提供回显与电源监测示例，运行前请确认设备支持对应指令，核对回包格式和预期值。

## 文件和设备

1.0.0 使用独立的本机设置。录制只接受文件头 `format` 为 `"WaveTrace-1.0.0"` 的 `.wtr`。原始收发 CSV 和接收 BIN 可直接回放。

- 在 **本机配置 → 导入配置** 中可读取 `version` 为 `"1.0.0"` 的 `.wtp`。导入连接参数、解析规则、命令、显示设置和自动化步骤后，改动不会写回原文件。导入不会连接设备或自动发送，程序也不会记住 MQTT 密码。
- `.wtr` 是逐行 JSON 录制。原始 RX/TX 字节以 Base64 保存，包含主机毫秒时间、来源备注、协议快照和标记。分享给同事前请检查录制中的真实载荷。
- 原始收发 CSV 的列为 `unix_ms,direction,bytes,hex`，按文件顺序回放，同毫秒记录也保留。波形导出的数值 CSV 用于曲线对比。BIN 只记录 RX，无真实时序，打开时需指定模拟速率。回放单文件上限 256 MiB 或 150 万事件。
- Windows BLE 使用原生 GATT，先在系统中配对并刷新设备，再填写服务与通知、写入特征 UUID。CAN 取决于已安装的厂商驱动和 Qt 插件。HID 需要对应的报告编号及长度。
- “总线分析”支持 I²C 和 SPI 的数字采样 CSV 导入，以及 CAN 的 DBC 整数信号和基础复用解码。CAN 输入可使用 candump 或带 CAN ID 的 WTR 文件。I²C 和 SPI 需要外部采样设备。
- 烧录目前支持 STM32CubeProgrammer CLI 和 ST-LINK 的 SWD/JTAG，需先识别目标，预览、确认后才写入并校验。RTT/SWO 日志需本机探针 TCP 服务。定位源文件需带调试信息的 ELF 和匹配的 addr2line。
- 这是 Windows x64 构建。实物串口、CAN、USB HID、BLE 和探针读写需要结合目标硬件确认。本项目的离屏自检不会向这些目标写入。

## 开发与构建

在 Windows x64 上使用 MSYS2 UCRT64 的 GCC、G++、GDB、CMake、Ninja 和 Qt 6。先在 UCRT64 终端安装依赖。

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,gdb,cmake,ninja,qt6-base,qt6-serialport,qt6-serialbus,qt6-connectivity,qt6-mqtt,hidapi}
```

将所用 UCRT64 的 `bin` 目录加入 PATH，确保 `cmake`、`gcc`、`g++` 和 `gdb` 指向同一套工具。用 VS Code 打开包含 `CMakeLists.txt` 和 `.vscode` 的源码根目录，安装 C/C++ 和 CMake Tools 扩展。

- 按 `Ctrl+Shift+B` 构建 Release，程序生成在 `build/native/WaveTrace.exe`。
- 选择 `WaveTrace 1.0.0 (Release)`，按 `Ctrl+F5` 编译并运行。
- 选择 `WaveTrace 1.0.0 (Debug)`，在源码中设置断点，按 `F5` 启动 GDB。调试版单独生成在 `build/debug/`。

使用 Qt Creator 时，打开 [CMakeLists.txt](CMakeLists.txt)，选择 [native-windows 或 native-windows-debug 预设](CMakePresets.json)。修改 `frontend/` 后需重新构建。重新链接前请退出正在使用该构建目录的程序。

也可以在源码根目录用 PowerShell 构建、测试并生成发布目录。

```powershell
cmake --preset native-windows
cmake --build --preset native-windows
ctest --preset native-windows
cmake --install build/native --prefix ../dist
```

最后一步会把程序、Qt 运行库、插件、WebView2 加载器和第三方声明收集到 `../dist/WaveTrace-1.0.0/`。分发时请保留整个目录。目标电脑需要安装 Microsoft Edge WebView2 运行时。构建安装器需要同一版本 Qt 的 Core 私有开发头文件。

### 发布可供旧版安装的更新

1. 将 `CMakeLists.txt` 与 `native/release.h` 中的版本同步递增，重新构建、测试并生成发布目录。
2. ZIP 内保留单一顶层版本目录。例如发布 `v1.0.1` 时，目录为 `WaveTrace-1.0.1/`，附件名为 `WaveTrace-v1.0.1-windows-x64.zip`。使用标准 ZIP 和正斜杠路径，附件不超过 256 MiB。
3. 在 GitHub 上为对应提交创建正式 Release，上传 ZIP 并设为最新版本。只有正式发布后旧版才会提示升级，单独推送源码、草稿和预发布版本不会触发提示。

自检覆盖解析与校验、字模和固件、分析和自动化、工程版本校验、录制回放、设备隔离及本机 TCP/UDP/MQTT 回环。另有加速生成的 90,000 帧测试序列，时间戳覆盖一小时，用来核对顺序、数据量与校验。实际硬件长时间运行需另测。第三方运行库声明在随包的 `licenses` 和 `THIRD-PARTY-NOTICES.txt` 中。

在 Windows 中运行 `WaveTrace.exe --screens <目录>` 可在隔离的离线环境中导出 6 张工作台截图。该命令按固定文件名写入，建议使用单独的目录。运行时需要 WebView2，无需连接开发板。

## 源码布局

从 [main.cpp](native/main.cpp) 进入应用。[native/CMakeLists.txt](native/CMakeLists.txt) 显式列出每个模块的编译单元，公共编译选项和依赖放在根目录的 CMakeLists.txt。

| 目录 | 职责 |
| --- | --- |
| [app](native/app/) | 窗口装配、会话导航和消息绑定。终端、本机配置、数据流和回放各有独立实现文件 |
| [frontend](frontend/) | designs 管理外观，studio 负责导航与工具索引，forms 更新表单，canvas 和 calculators 绘制仪器，终端和三轴姿态分别维护视图状态 |
| [web](native/web/) | WebView2 宿主、表单与画布模型、嵌套弹窗和会话消息。只接受当前视图内有效控件的操作 |
| [transport](native/transport/) | 设备连接与生命周期、数据收发、Windows 蓝牙后端 |
| [session](native/session/) | 字节编码、事件模型、异步录制、录制文件读取和格式校验 |
| [protocol](native/protocol/) | 流式分帧、Modbus、C 校验库、协议编辑器和校验界面 |
| [analysis](native/analysis/) | 采样历史、波形、频谱、三维姿态、仪表盘 |
| [tools](native/tools/) | 字节和计算工具、字模、固件、调试、逻辑分析和 DBC 解码 |
| [automation](native/automation/) | 用例步骤、响应匹配、自动应答、测试报告 |
| [tests](native/tests/) | 工作台集成、通信回环、文件读写和版本校验测试。模块内部的自检随模块维护 |

**维护约定**。新增功能放入对应目录，并在模块清单登记源文件。跨模块引用使用从 `native/` 开始的路径，模块内部共享细节放在私有头文件中。按 [格式配置](native/.clang-format) 统一排版。注释说明数据单位、线程归属、协议约束和异常处理原因。

**数据流**。设备和回放统一进入 `Workbench::ingest`。原始批次先写入录制队列，再由协议层解出零到多帧。波形点按会话内帧号关联原始数据。所有自动发送请求都需要经过 `Workbench::dispatch` 的连接和回放状态检查。

工作台按 100 毫秒批量更新，实时预览过载时会显示跳过条数。终端预览每条前 256 字节，双击可查看完整报文。工作台波形最多保留 120 秒或 12000 个点，需要完整数据请先开启 WTR 录制。姿态预览支持标准 IMU 名称与常用别名，默认加速度为 g、角速度为度每秒。自定义字段、单位和滤波参数请进入 **分析 → 三维姿态**。
