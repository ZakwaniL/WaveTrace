# WaveTrace 波迹

Windows x64 嵌入式开发工具箱。连接设备后，可以在同一窗口查看报文、波形、三轴姿态和频谱，也能把数据实时共享给本机程序。

**[下载 1.1.0 安装程序](https://github.com/ZakwaniL/WaveTrace/releases/download/v1.1.0/WaveTrace-v1.1.0-windows-x64-Setup.exe)**　·　[使用指南](docs/guide.md)　·　[CLI 接口](docs/cli.md)　·　[更新日志](CHANGELOG.md)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/web-night.png">
  <img alt="WaveTrace 终端同时显示波形、三轴姿态、频谱和收发记录" src="docs/web-terminal-all.png">
</picture>

## 主要功能

- **通信调试**　串口、TCP、UDP、MQTT、蓝牙 BLE、CAN / CAN FD 和 USB HID，内置[本机 MQTT 服务器](docs/guide.md#在本机启动-mqtt-服务器)。
- **数据分析**　协议解析、波形测量、姿态显示、FFT 频谱和录制回放。点击采样点即可定位原始报文。
- **程序联调**　用 [WebSocket](docs/guide.md#本机数据共享) 订阅原始收发或解析结果，用 [CLI](docs/cli.md) 查询设置和控制调试窗口。
- **[工具箱](docs/web-catalog.png)**　[元件库](docs/guide.md#元件库)、串口速率计算、Modbus、校验计算、点阵字库、固件和总线分析等。

## 快速开始

安装后按 `Ctrl+B` 连接串口，选择解析方式，展开需要的图表。没有开发板时，可打开 **工具箱 → 录制与回放 → 电压跌落样例** 体验。

首次启动可选择是否在本机保存 7 天[操作日志](docs/guide.md#操作日志)，默认关闭，随时可在 **关于** 中更改。命令行默认允许本机操作，可按 `F1` 改为只读或关闭。

## 从源码构建

在 MSYS2 的 UCRT64 终端安装依赖。

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,qt6-base,qt6-serialport,qt6-serialbus,qt6-connectivity,qt6-mqtt,qt6-websockets,mosquitto,hidapi,nsis}
```

在仓库根目录运行 `.\Build-UCRT64.cmd` 编译程序，或运行 `.\Build-Setup.cmd` 生成安装包。产物位于 `dist`，运行需要 [WebView2](https://developer.microsoft.com/microsoft-edge/webview2/)。
