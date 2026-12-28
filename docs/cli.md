# WaveTrace CLI 接口参考

适用于 **WaveTrace 1.1.1**。Windows 使用程序目录内的 `WaveTrace-cli.exe`，macOS 使用应用包里的 `WaveTrace-cli`。命令行工具和图形界面应来自同一份安装。

[快速上手](#快速上手) · [命令速查](#命令速查) · [工具名](#工具名) · [MQTT](#mqtt-本机联调) · [WebSocket](#实时数据共享) · [JSON 接口](#json-接口) · [故障排查](#故障排查)

## 快速上手

macOS 在终端运行以下命令。后文的 PowerShell 调用中，`& $cli` 对应这里的 `"$cli"`，命令参数和 JSON 结构相同。

```sh
cli="/Applications/WaveTrace.app/Contents/MacOS/WaveTrace-cli"
"$cli" --version
"$cli" list
```

Windows 在程序目录打开 PowerShell。以下命令只查询状态，适合先确认窗口和设备。

```powershell
$cli = '.\WaveTrace-cli.exe'
& $cli --version
& $cli list
$w = Read-Host '输入 list 中目标窗口的 window 值'
& $cli -w $w status
& $cli -w $w settings terminal
& $cli -w $w messages 5
```

- `list`、`new`、`mqtt check` 是全局命令。其余窗口命令使用 `-w ID` 或 `--window ID`，放在命令名之前。只有一个可用窗口时可省略。
- 选取 `windows[].window`，不要填进程号 `pid`。窗口重启或关闭后重新开放 CLI 时，先重新执行 `list`。
- `--help` 和 `--version` 输出文本。业务命令向标准输出写一行 UTF-8 JSON。成功返回 `ok: true` 和退出码 `0`，失败返回 `ok: false`、`error` 和退出码 `1`。PowerShell 可用 `ConvertFrom-Json` 读取结果。
- `accepted: true` 表示命令已受理。连接、订阅、开启服务等异步操作要等状态变化。发送超时后先核对记录，避免重复发送。

### 访问权限

Windows 通过本机命名管道通信，macOS 使用 Unix 域套接字。CLI 只访问同一用户、同一登录会话和同一安装目录下的窗口。每个窗口的权限可在 **F1 → 本机命令行** 中调整。

| 模式 | 允许的操作 |
| --- | --- |
| 允许操作 `control`（默认） | 查询、切换工具、修改允许的设置、连接和收发数据 |
| 只读 `read` | 查询设置、状态和最近消息，显式指定 `--payload` 时仍能读取报文正文。不能执行 `call -`、启停服务或切换页面 |
| 关闭 `off` | 该窗口停止接受 CLI 访问，不再出现在 `list` 中 |

CLI 访问权限与 WebSocket 共享独立。要撤销已复制的共享地址，请在顶栏停止共享。**关于 → 本地操作日志** 中的日志选择由用户决定，CLI 无权代选。

## 命令速查

方括号中的参数可以省略。下表省略了程序名和窗口选择参数。

| 命令 | 用途和返回内容 |
| --- | --- |
| `list` | `windows[]` 列出可访问窗口。逐项检查 `ok`，个别窗口可能未响应 |
| `new` | 用临时配置新建独立调试窗口，返回 `window`。仍能连接真实设备 |
| `status` | `initialized` 表示界面就绪，`active` 包括连接中或监听中，`ready` 表示可以收发。另有 `source`、`rx`、`tx`、`recording`、`replay` |
| `tools` / `open TOOL` | 列出或打开工具。例如 `open scope` 在终端中展开波形，返回的 `view` 仍可能为 `terminal` |
| `settings [TOOL]` | 读取全部或指定工具。`tools.<名称>.ui` 是界面值，可能含草稿。`native` 是可用的原生设置或状态。尚未访问的工具可能只有默认值 |
| `panel` | 返回当前原生表单的 `page`、`tab`、`epoch` 和 `fields[]`，不读取弹窗 |
| `messages [N] [--payload]` | 返回最近 1 至 100 条原始记录，默认 20 条，按时间顺序排列。`--payload` 放在最后 |
| `disconnect` | 断开当前设备连接。本机 MQTT 服务和数据共享各有独立停止命令 |
| `close` | 仅能关闭由 `new` 创建且未在录制的独立调试窗口 |
| `call -` | 从标准输入读取一条 JSON 请求，见下文 |

### 读取接收记录

```powershell
$batch = & $cli -w $w messages 20 --payload | ConvertFrom-Json
$batch.messages | Where-Object direction -eq 'RX' |
    Select-Object time, peer, size, text, hex, truncated
```

`available` 是当前缓存的记录数。每条记录包含 `time`（Unix 毫秒）、`id`、`direction`、`peer`（主题、对端或备注）和 `size`（完整字节数）。加 `--payload` 后每条最多读取前 4096 字节，返回 `hex`、`truncated`，字节为有效 UTF-8 时还会返回 `text`。请妥善保管命令输出。持续接收建议用 [WebSocket](#实时数据共享)。

## 工具名

以下 27 个名字可以传给 `open` 或 `settings`。名称区分大小写，用 `tools` 可获取当前版本的实际列表。

| 类别 | 名称 |
| --- | --- |
| 终端与分析 | `terminal` 终端、`scope` 波形、`axis` 姿态、`spectrum` 频谱 |
| 设备与网络 | `mqtt` 客户端、`broker` 本机 MQTT 服务、`tcp` TCP 客户端和服务端、`udp` UDP、`ble` 蓝牙、`can` CAN、`hid` USB HID |
| 协议与收发 | `sender` 高级发送、`protocol` 解析设置、`crc` 校验、`modbus` Modbus、`playback` 录制与回放、`serialRate` 串口速率 |
| 开发工具 | `bytes` 字节与位、`hardware` 硬件计算、`glyph` 点阵字库、`firmware` 固件文件、`debug` 烧录与调试、`bus` 总线分析、`automation` 自动化、`eda` 元件库 |
| 工作区 | `projects` 本机配置、`catalog` 工具箱 |

`settings share` 是额外的状态查询。共享位于顶栏，没有 `open share` 命令。能打开工具不代表可以通过 CLI 执行其全部功能。

## MQTT 本机联调

在程序目录的 PowerShell 中逐段执行。以下示例单独开一个窗口，用本机端口 `18883` 自发自收。

```powershell
$cli = '.\WaveTrace-cli.exe'
$session = & $cli new | ConvertFrom-Json
if (-not $session.ok) { throw $session.error }
$w = $session.window
& $cli -w $w broker start 18883
& $cli -w $w status
```

等 `broker.status` 为 `running` 后连接。若仍在启动，重复查询 `status`。

```powershell
& $cli -w $w broker connect
& $cli -w $w mqtt status
```

等 `tools.mqtt.native.connected` 为真，且 `subscriptions` 中 `wavetrace/rx` 的状态为 `subscribed` 后再发送。

```powershell
& $cli -w $w mqtt publish wavetrace/rx 'roll=15,pitch=10,yaw=30' 1
& $cli -w $w messages 5 --payload
& $cli -w $w broker logs
```

收到同一主题的 `TX` 和 `RX` 两条记录即完成一次回环。结束后清理示例窗口。

```powershell
& $cli -w $w disconnect
& $cli -w $w broker stop
& $cli -w $w close
```

| 命令 | 说明 |
| --- | --- |
| `broker start [PORT]` / `broker stop` | 启停本机服务。快捷命令监听 `127.0.0.1`，默认端口 `1883`，无需账号 |
| `broker connect` | 用当前窗口的 MQTT 客户端连接它的本机服务 |
| `broker status` / `broker logs` | 读取 `tools.broker.native`，或从 `events` 读取本机服务器运行日志。与操作日志分开 |
| `mqtt connect HOST PORT [ID]` | 通过普通 TCP 连接指定服务器。多个客户端请使用不同的 Client ID |
| `mqtt subscribe TOPIC [QOS]` / `mqtt unsubscribe TOPIC` | 添加或移除订阅，QoS 为 0、1 或 2，默认 0 |
| `mqtt publish TOPIC TEXT [QOS]` | 发布文本。包含空格时用引号包裹，快捷命令不保留消息 |
| `mqtt publish-hex TOPIC HEX [QOS]` | 发布二进制，例如 `mqtt publish-hex wavetrace/tx '00 41 FF' 1` |
| `mqtt status` / `mqtt check` | 前者查看当前客户端，后者跨窗口检查主题匹配，不能带 `-w` |

`mqtt check` 比较各窗口**发布框里的主题**和已确认的订阅，按服务器、端口和 TLS 状态匹配。`publishers[].matches[]` 给出候选窗口、匹配的 `filters` 和是否自收 `self`。另有 `servers`、`unavailable`。检查不会发送消息，不能证明消息已送达。CLI 单次发布所给的主题可能与发布框不同。

## 实时数据共享

用 `share start [PORT] [raw|parsed|both]` 为当前窗口启动本机 WebSocket 服务，默认端口 `8765`，默认模式 `raw`。以下示例假定已用 `list` 选好窗口并设置 `$cli` 和 `$w`。

```powershell
$share = & $cli -w $w share start 8765 both | ConvertFrom-Json
if (-not $share.ok) { throw $share.error }
& $cli -w $w settings share
```

| 模式 | 连接地址 | 消息内容 |
| --- | --- | --- |
| `raw` | `$share.rawUrl` | 原始收发批次，`hex` 为无空格十六进制，有效 UTF-8 数据另有 `text` |
| `parsed` | `$share.parsedUrl` | 解析后的接收帧，`values` 是字段和值，`error` 非空表示解析错误，`batchId` 指向完成解帧的批次 |
| `both` | 两个地址 | 接收程序分别连接需要的流 |

- 仅监听 `127.0.0.1`，每条 WebSocket 消息是一个 JSON 文本帧。公共字段为 `type`、`id`、`time`（Unix 毫秒）、`source`、`direction`、`peer` 和 `bytes`。MQTT 的 `peer` 是主题。
- 用 `share status` 查看状态。在允许操作的窗口里，此命令及成功的 `share start` 会返回带临时密钥的地址。不要公开地址。只读模式和 `settings share` 不返回地址，后者的统计在 `tools.share.native`。
- `rawClients` 和 `parsedClients` 是在线连接数，两路共用 16 个名额。`rawCount` 和 `parsedCount` 按发出的消息计数，同一条发给多个接收端只计一次。`dropped` 记录失败的投递。
- 只推送当前窗口后续的实时数据。MQTT 客户端需订阅所需主题。TCP 服务端和 UDP 只解析当前选中对端的接收数据。WebSocket 不接收设备操作指令。
- 使用 `& $cli -w $w share stop` 停止共享。重启后地址会变化，多窗口同时共享要使用不同端口。

## JSON 接口

`call -` 从标准输入读取一个 UTF-8 JSON 对象，最多 512 KiB。每次执行只发一条请求，传入原对象即可。该接口需要允许操作权限，包括查询端口和计算校验。

```powershell
$OutputEncoding = [Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
'{"type":"ports"}' | & $cli -w $w call -
'{"type":"mode","mode":"text"}' | & $cli -w $w call -
'{"type":"options","timestamps":false}' | & $cli -w $w call -
'{"type":"crc","hex":"31 32 33 34 35 36 37 38 39"}' | & $cli -w $w call -
```

最后一条的 `data.crc32` 去掉空格后为 `CBF43926`。以下各行是独立请求，按需选一行传给 `call -`。连接和发送会操作目标窗口的真实设备。

### 串口和解析

```json
{"type":"connect","port":"COM3","baud":115200,"bits":8,"parity":"N","stop":1}
```

| `type` | 请求字段或结果 |
| --- | --- |
| `ports` | 从 `data.ports` 读取可用端口，用实际端口替换示例的 `COM3` |
| `connect` | `baud` 为 50 至 4000000 的整数，`bits` 为 5 至 8，`parity` 为 N/E/O/M/S，`stop` 为 1、1.5 或 2。`flow` 可用 `无`、`RTS/CTS`、`XON/XOFF`、`DSR/DTR`，默认无。实际支持范围由驱动决定 |
| `baud` | 断开后设置波特率，例如 `{"type":"baud","baud":9600}` |
| `send` | `{"type":"send","text":"41 42","hex":true,"ending":0}`。`hex` 和 `ending` 必填。文本用 `hex:false`，十进制字节另加 `dec:true`。行尾 0/1/2/3 对应无、CR、LF、CRLF。含行尾最多 32768 字节 |
| `disconnect` | 断开当前数据源 |
| `mode` | `mode` 可选 `auto`、`text`、`template`、`justfloat`、`power`、`binary`、`modbus-rtu`、`modbus-ascii`、`modbus-tcp` |
| `options` | 可独立传 `timestamps`、`raw`、`encoding`、`display`、`layout`、`splitY`、`railCollapsed` 等。`layout:"all"` 显示三图和终端。用 `settings terminal` 回查是否生效 |
| `crc` | 输入 `hex`，从 `data` 读取 `size`、`crc16`、`crc32` 和 `lrc` |

### TCP、UDP 和蓝牙

使用 `type:"channel"`，`source` 选择通信方式。连接时使用 `action:"connect"`，把参数放在 `config` 内。一个窗口同一时间只有一个活动数据源。

```json
{"type":"channel","source":"udp","action":"connect","config":{"bind":"127.0.0.1","local":6000,"peer":"127.0.0.1","port":6001}}
```

| `source` | 连接时的 `config` | 其他操作 |
| --- | --- | --- |
| `tcp` | `{"host":"127.0.0.1","port":9000}` | `send`、`disconnect` |
| `server` | `{"listen":"127.0.0.1","serverPort":9000}` | `target` 选中客户端，`kick` 断开客户端，均传顶层字符串 `id`。发送时带上当前 `tools.tcp.native.selected` 的值作为 `id` |
| `udp` | 见上方示例 | 用 `target` 更换对端。发送时顶层 `peer` 和 `port` 必须与当前目标一致 |
| `ble` | `device` 为设备 ID，`service`、`notify`、`writable` 为对应 UUID | 未连接时用 `refresh` 扫描，`discover` 传 `id`，`read` 传 `id`、`service` 和 `characteristic`。用 `settings ble` 查询设备和服务 |

发送请求把 `payload`、`format` 放在顶层，格式支持 `text`、`json`、`hex`、`dec`。例如，连接上方 UDP 目标后发送 3 个字节。

```json
{"type":"channel","source":"udp","action":"send","peer":"127.0.0.1","port":6001,"format":"hex","payload":"01 02 FF"}
```

### MQTT、共享和表单

| `type` | 允许的操作 |
| --- | --- |
| `mqtt` | `connect` 的 `config` 包含 `broker`、`port`、`tls`，可加 `clientId`、`version`、`keepAlive`、`subscriptions` 等。`subscribe`、`unsubscribe` 使用顶层 `topic`，订阅需传 `qos`。发布见下方示例 |
| `mqttBroker` | `start`、`stop`、`connect`、`refresh`。本机启动示例为 `{"type":"mqttBroker","action":"start","host":"127.0.0.1","port":1883,"auth":false}` |
| `share` | `{"type":"share","action":"start","port":8765,"mode":"both"}` 或 `{"type":"share","action":"stop"}`。通过 `call -` 启动不会返回连接地址 |
| `form` | 先读 `panel`，传回当前的 `epoch` 和控件 `id`。`op:"set"` 设置普通单行文本或数值，`op:"select"` 选择选项或页签，`value` 为从 0 开始的索引。页面变化后重新获取编号 |

```json
{"type":"mqtt","action":"publish","topic":"wavetrace/tx","format":"text","payload":"hello","qos":1,"retain":false}
```

`call -` 只接受上述类型。没有通用的点击按钮、代确认弹窗、修改 CLI 权限、启动烧录或执行脚本接口。

## 故障排查

| 现象 | 检查步骤 |
| --- | --- |
| 未发现窗口 | 确认 CLI 与主程序来自同一目录，并检查 F1 中的访问模式 |
| 提示窗口未就绪或打开超时 | 先执行 `list` 核对窗口，再检查 `initialized` 和当前弹窗。超时后先查状态再决定是否重试 |
| 已连接但没有收到 MQTT 消息 | 确认服务地址、端口、TLS 和 Client ID，再核对订阅状态、发布主题及 `messages` 中实际的 RX 记录 |
| 有原始数据但没有解析结果 | 检查模式、对端和帧边界。串口或 TCP 文本需换行，MQTT 和 UDP 可按独立消息结束 |
| 共享地址连接失败 | 检查端口和在线数。停止或重启共享后，重新获取当前地址 |
