# WaveTrace CLI 接口参考

## 1.4.0 新增命令

用 `-w ID` 选择窗口，涉及实际发送和修改的操作要求该窗口允许控制。

| 命令 | 用途 |
| --- | --- |
| `speed start [超时毫秒]` | 开始被动测速，需要已连接。默认 1000 ms |
| `speed start -` | 从标准输入接收 JSON 参数，可填 `timeoutMs`、`sequenceField` 和 `sequenceBits` |
| `speed status` / `settings serialRate` | 读取实时数据或本次停止后的统计。速率单位为 B/s，时间单位为 ms，累计时长 `seconds` 为秒 |
| `speed stop` / `speed clear` | 停止并保留结果，或在停止后清空 |
| `logic run -` | 从标准输入读取包含 CSV 文本的 JSON，离线解码，不访问文件路径 |
| `mqtt clear-retained TOPIC --confirm` | 明确确认后清除该主题的保留消息，会对服务器产生实际影响 |
| `settings mqtt` | 查看保存的配置、待退订项及主题预览统计 |
| `settings scope` | 查看 `native.measurements.channels` 与 `native.triggerState`。缺乏可靠时间信息时周期类指标返回 null 和原因 |
| `settings http` | 查看当前窗口的环境数量、变量数量与批量运行进度。批量发送由图形界面启动 |

测速中 `rxBps`、`txBps` 表示最近一秒的接收与发送字节数，`avgRxBps`、`avgTxBps` 为全程平均。单问单答可查看 `p50Ms`、`p95Ms`、`maxMs`、`timeouts`、`overlaps`。只有设备带递增序号时才传入字段名，位宽可选 8、16、32，返回 `gaps`、`duplicates`、`backwards`、`ignored`、`gapPercent`。参数与统计口径见[实际测速](guide.md#实际测速)。

自 1.4.1 起，`gaps` 为尚未补回的缺帧估计，`tentativeGaps` 为其中仍在乱序窗口内的数量，`recovered` 为累计补回数量。停止时 `pending` 为 false，`unfinished` 表示停止瞬间仍有未完成的应答，该次未计为超时。单次触发捕获保留期间，可通过 `settings scope` 中的 `native.triggerState.browsing` 判断当前是否在查看捕获区间以外的数据。

`logic run -` 要求 `protocol` 取 `i2c`、`spi` 或 `uart`，`csv` 为文本，`unit` 取 `s`、`ms`、`us`、`ns`，默认秒。整条 JSON 仍受 512 KiB 限制。可用 `columns` 指定从 1 开始的列号，默认按下列顺序。

- I²C 依次为时间、SCL、SDA。
- SPI 依次为时间、SCK、MOSI、MISO、CS，后两项可设为 0。参数有 `mode`、`wordBits`、`lsb`、`highCs`。
- UART 依次为时间、RX。参数有 `baud`、`bits`、`parity`（N、E、O）、`stops`、`invert`。默认 115200、8N1。

返回事件总数、NACK、截断、校验和停止位错误，以及最多 1000 条事件和每方向 32768 字节的十六进制预览。超出时 `truncated` 为真。

`call -` 的 `mqtt` 类型支持 `saveProfile`（name、config）、`removeProfile`（name）和 `clearRetained`（topic 与 confirmTopic 必须完全相同）。

## 版本与入口

本文适用于 WaveTrace 1.4.1。可用 `--help` 和 `tools` 核对当前版本的命令与工具。

[OTA 服务](#ota-服务) · [转换与转发](#转换与转发) · [数据处理](#数据处理) · [网络工具](#带宽测试与网络诊断)

Windows 使用程序目录内的 `WaveTrace-cli.exe`，macOS 使用应用包里的 `WaveTrace-cli`。命令行工具和图形界面应来自同一份安装。

[快速上手](#快速上手) · [命令速查](#命令速查) · [工具名](#工具名) · [MQTT](#mqtt-本机联调) · [HTTP](#http-调试) · [WebSocket](#实时数据共享) · [JSON 接口](#json-接口) · [故障排查](#故障排查)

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

以下 35 个名字可以传给 `open` 或 `settings`。名称区分大小写，用 `tools` 可获取当前版本的实际列表。

| 类别 | 名称 |
| --- | --- |
| 终端与分析 | `terminal` 终端、`scope` 波形、`axis` 姿态、`spectrum` 频谱 |
| 设备与网络 | `mqtt` 客户端、`broker` 本机 MQTT 服务、`http` HTTP 调试、`tcp` TCP 客户端和服务端、`udp` UDP、`ble` 蓝牙、`can` CAN、`hid` USB HID |
| 协议与收发 | `sender` 高级发送、`protocol` 解析设置、`crc` 校验、`modbus` Modbus、`playback` 录制与回放、`serialRate` 串口速率 |
| 开发工具 | `bytes` 字节与位、`hardware` 硬件计算、`glyph` 点阵字库、`firmware` 固件文件、`debug` 烧录与调试、`bus` 总线分析、`automation` 自动化、`eda` 元件库 |
| 工作区 | `projects` 本机配置、`catalog` 工具箱 |
| 网络与固件 | `ota` 升级模拟、`bandwidth` 带宽测试、`netdiag` 网络诊断、`relay` 转换与转发 |
| 数据处理 | `codec` 编码解码、`timestamp` 时间戳转换、`regex` 正则调试 |

`settings share` 是额外的状态查询。共享位于顶栏，没有 `open share` 命令。能打开工具不代表可以通过 CLI 执行其全部功能。

## MQTT 本机联调

新配置默认使用 MQTT **3.1.1**，没有预设发布或订阅主题。已有配置沿用保存的版本。本机服务器可同时接入 **3.1、3.1.1 和 5.0** 客户端。

单窗口自发自收时，先用 `new` 创建独立窗口，后续命令用 `-w ID` 指定它。

1. 执行 `broker start [PORT]`，用 `status` 确认 `broker.status` 为 `running`，再执行 `broker connect`。
2. 用 `mqtt status` 确认 `tools.mqtt.native.connected` 为真，检查 `version`，再用 `mqtt subscribe TOPIC` 订阅自己的主题。
3. 等 `tools.mqtt.native.subscriptions[]` 中相应主题的 `state` 为 `subscribed`，用 `mqtt publish TOPIC TEXT` 向同一主题发布。执行 `messages 5 --payload` 核对 `TX` 和 `RX`。
4. 结束后依次执行 `disconnect`、`broker stop` 和 `close`。

| 命令 | 说明 |
| --- | --- |
| `broker start [PORT]` / `broker stop` | 启停本机服务。快捷命令监听 `127.0.0.1`，默认端口 `1883`，无需账号 |
| `broker connect` | 使用当前客户端选定的协议版本和本机服务器的连接参数 |
| `broker status` / `broker logs` | 读取 `tools.broker.native`，或从 `events` 读取本机服务器运行日志。与操作日志分开 |
| `mqtt version VERSION` | 断开连接并退出回放后，选择 `3.1`、`3.1.1` 或 `5.0`。与客户端界面同步，`mqtt status` 返回 `tools.mqtt.native.version` |
| `mqtt connect HOST PORT [ID]` | 按当前协议版本通过普通 TCP 连接。多个客户端应使用不同的 Client ID。TLS 和认证参数通过 `call -` 设置 |
| `mqtt subscribe TOPIC [QOS]` / `mqtt unsubscribe TOPIC` | 添加或移除订阅，QoS 为 0、1 或 2，默认 0 |
| `mqtt publish TOPIC TEXT [QOS]` | 发布文本。包含空格时用引号包裹，快捷命令不保留消息 |
| `mqtt publish-hex TOPIC HEX [QOS]` | 发布十六进制字节。两种发布命令均默认使用 QoS 0 |
| `mqtt status` / `mqtt check` | 前者查看当前客户端，后者跨窗口检查主题匹配，不能带 `-w` |

`mqtt check` 比较各窗口**发布框里的主题**和已确认的订阅，按服务器、端口和 TLS 状态匹配。`publishers[].matches[]` 给出候选窗口、匹配的 `filters` 和是否自收 `self`。另有 `servers`、`unavailable`。检查不会发送消息，不能证明消息已送达。CLI 单次发布所给的主题可能与发布框不同。

### MQTT 连接选项

用 `call -` 传入 `type: "mqtt"` 和 `action: "connect"`，以下选项放在 `config` 对象中。

| 字段 | 作用 |
| --- | --- |
| `cleanSession` | 是否清理旧会话，5.0 对应 Clean Start。需要恢复会话时应使用固定的 `clientId` |
| `sessionExpiry` | MQTT 5.0 的会话过期秒数，0 至 4294967295 |
| `connectTimeout` | 连接超时，1 至 120 秒 |
| `autoReconnect` | 成功连接后若异常掉线，等待 1、2、4、8、16、30 秒重试，最长间隔 30 秒。主动断开会取消重试 |
| `will` | 遗嘱对象，包含布尔值 `enabled`、`retain`，主题 `topic`，整数 `qos`，`format` 为 `text` 或 `hex`，正文 `payload` 最多 32768 字节 |

`mqtt status` 返回 `tools.mqtt.native.reconnecting` 和 `retryIn`。设置中只包含遗嘱元数据和模板名称，不返回密码、遗嘱正文或模板正文。

## HTTP 调试

| 命令 | 用途 |
| --- | --- |
| `open http` | 打开 HTTP 编辑器。直接发送请求时可省略 |
| `http status` / `settings http` | 查询 `tools.http.ui` 的编辑选项和计数。`tools.http.native.busy` 表示界面请求进行中，`cliBusy` 表示命令行请求进行中。查询不返回凭据或正文 |
| `http METHOD URL` | 发送不带正文的请求。URL 含特殊字符时请用引号包裹 |
| `http send -` | 从标准输入读取单个 UTF-8 JSON 对象。需要认证、正文或附件时使用 |
| `http run -` | 发送带变量或脚本的请求，返回响应和测试记录。请只运行可信脚本 |

发送需要 `control` 权限，每个窗口同时只能执行一条来自 CLI 的 HTTP 请求。命令等待响应后返回，独立于界面中的请求和历史记录。使用 `http send -` 时，将下列字段放在 JSON 顶层。

| 字段 | 要求 |
| --- | --- |
| `method`、`url` | 必填。方法为 `GET`、`HEAD`、`POST`、`PUT`、`PATCH`、`DELETE` 或 `OPTIONS`。完整 HTTP 或 HTTPS 地址编码后最长 8192 字节，不能内嵌用户名和密码 |
| `headers` | 数组，每项含字符串 `key` 和 `value`。名称不区分大小写，不能重复。含认证信息在内最多 128 项、64 KiB。`Host`、`Content-Length` 等由客户端管理 |
| `auth` | `type` 默认 `none`。`basic` 使用 `username`、`password`，`bearer` 使用 `token`。启用认证时不要再传 `Authorization` 请求头 |
| `bodyType`、`body` | 默认 `none`。选 `json`、`text` 或 `form` 时，`body` 必须是字符串。JSON 传序列化后的文本，表单传已编码的键值串。GET 和 HEAD 不接受正文 |
| `parts` | `bodyType` 为 `multipart` 时必填，包含 1 至 128 项。`body` 省略或传空字符串，客户端自动生成 `multipart/form-data` 的边界 |
| `timeoutMs` | 整数，100 至 120000 毫秒，默认 15000 |
| `followRedirects` | 布尔值，默认 `true`，最多跳转 5 次。跨源跳转会清除自定义请求头，阻止重发非空正文。禁止从 HTTPS 降级到 HTTP |

**文件表单。** 每项填写字段名 `key` 和 `type`，可选 `contentType`。`text` 项传字符串 `value`，`file` 项传纯文件名 `fileName` 和标准 Base64 字符串 `dataBase64`，按需保留末尾的 `=`，不要换行。CLI 不接受本机路径或界面的 `fileId`。`http send -`、`http run -` 和 `call -` 的 **512 KiB** 限制均按整个标准输入计算，包含编码后的文件数据及 JSON。

**运行脚本**　`http run -` 在上述请求字段之外还接受以下可选字段。命令不读取窗口内的变量、脚本、文件或认证。单段脚本限时 2 秒，最多 32768 个字符。预处理后的请求和上下文仍受窗口消息大小限制。

| 字段 | 内容 |
| --- | --- |
| `variables` | 键值对象。值可为字符串、数字或布尔值。在请求中用 `{{变量名}}` 引用 |
| `preScript` | 请求前 JavaScript。可设置变量和请求头。异常或断言失败时不发送 |
| `testScript` | 响应后 JavaScript。可读取响应、运行测试。网络错误或响应被截断时跳过 |
| 返回的 `tests` | 记录数组，每项含 `stage`、`type`、`label` 和 `error`。类型有 `pass`、`fail`、`skip`、`log` |

测试失败时 `ok` 为 `false`，已收到的响应仍可读取。脚本支持范围见[请求脚本与响应测试](guide.md#请求脚本与响应测试)。`http send -` 和 `call -` 不执行脚本。界面脚本需要单独勾选启用。

**以 `status` 判断 HTTP 结果。** 收到 4xx 或 5xx 响应时，`ok` 仍可能为 `true`。参数或网络错误返回 `ok: false` 和 `error`。响应顶层还包含 `headers`、`body`、`base64`、`bytes`、`elapsedMs` 和 `truncated`。若 `base64` 为真，先解码 `body`。界面的「下载」按钮可直接写入最大 4 GiB 的文件，此模式只通过原生文件对话框选择保存位置。命令行响应正文最多保留 8 MiB，正文或响应头超限时检查 `truncated`。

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
| `mode` | `mode` 可选 `auto`、`text`、`template`、`justfloat`、`binary`、`modbus-rtu`、`modbus-ascii`、`modbus-tcp` |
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

### MQTT、HTTP、共享和表单

| `type` | 允许的操作 |
| --- | --- |
| `mqtt` | `version` 使用顶层字符串 `version`。`connect` 的 `config` 必填 `broker`、`port`、`tls`，可传 `clientId`、`version`、`keepAlive`（秒）、`username`、`password`、`topic`、`qos` 和 `subscriptions`。每项订阅含 `topic`、`qos`，最多 64 项。省略版本时沿用当前选择 |
| `mqtt` | `subscribe`、`unsubscribe` 使用顶层 `topic`，订阅需传 `qos`。`publish` 必填 `topic`、`format`（`text`、`json` 或 `hex`）、`payload`、`qos` 和布尔值 `retain`。单条消息为 1 至 32768 字节 |
| `mqttBroker` | `start`、`stop`、`connect`、`refresh`。`start` 需传 `port`，`host` 默认 `127.0.0.1`。监听本机局域网地址时必须设置 `auth: true` 并传 `username` 和 `password` |
| `http` | 仅支持 `action: "send"`，其余顶层字段和返回值同 [HTTP 调试](#http-调试) 中的 `http send -` |
| `share` | `{"type":"share","action":"start","port":8765,"mode":"both"}` 或 `{"type":"share","action":"stop"}`。通过 `call -` 启动不会返回连接地址 |
| `form` | 先读 `panel`，传回当前的 `epoch` 和控件 `id`。`op:"set"` 设置普通单行文本或数值，`op:"select"` 选择选项或页签，`value` 为从 0 开始的索引。页面变化后重新获取编号 |

`call -` 还支持下方的 OTA、转发、数据处理和网络工具。没有通用的点击按钮、代确认弹窗、修改 CLI 权限、启动烧录或执行脚本接口。

## OTA 服务

`ota start -` 从标准输入读取一个 JSON 对象，启动当前窗口的临时 HTTP 固件服务。也可在相同对象中加上 `"type":"ota","action":"start"`，用 `call -` 提交。启动、停止、清空和 `call -` 均需要控制权限。

| 字段 | 说明 |
| --- | --- |
| `file` | 必填，本机非空固件的绝对路径，最大 4 GiB。支持 bin、hex、img、uf2、ota、dfu、s19、srec。拒绝符号链接和 UNC 路径 |
| `model`、`version` | 必填，设备型号和固件版本，每项最多 64 个可见字符 |
| `host`、`port` | 默认 `127.0.0.1:8088`，端口 0 表示自动分配。限本机回环、私有或链路本地 IPv4 网卡 |
| `limitKbps`、`simulate503` | 每个下载连接的 KiB/s 上限，0 表示不限速。模拟 503 只影响固件下载 |

先轮询 `ota status`，待 `running` 为真后读取 `manifestUrl` 和 `firmwareUrl`。设备可以从清单读取 `model`、`version`、`size`、`sha256` 和 `url`。固件下载支持单段 Range。服务使用无认证 HTTP，只在可信网络共享固件。`ota clear` 清空请求记录，`ota stop` 取消准备或停止服务并释放临时副本。

## 转换与转发

先在同一窗口建立设备连接。用 `relay start -` 传入另一端的参数，或用 `call -` 在顶层添加 `type: "relay"` 和 `action: "start"`。以下命令会把当前连接收到的完整行转为 HEX 文本，发送给本机 UDP 接收端。

```powershell
'{"mode":"udp","host":"127.0.0.1","port":9000,"local":9001,"direction":"out","framing":"line","conversion":"hex"}' | & $cli -w $w relay start -
& $cli -w $w relay status
& $cli -w $w relay stop
```

- `mode` 支持 `tcp` 客户端、`udp` 和 `mqtt` 客户端，均需 `host` 和 `port`。UDP 还需本地端口 `local`，`bind` 默认回环地址，只收指定对端的数据。
- `direction` 可选 `out`（当前连接发往转发端）、`in`（回传）或 `both`（双向）。MQTT 使用 `topic` 发布，使用 `subscribe` 订阅，可选 `version`、`qos`、`tls`、`username`、`password`。回传至当前 MQTT 连接时需给出 `mainTopic`。
- `framing` 为 `packet`（接收批次）或 `line`（按 LF 和 CRLF 分行）。`conversion` 可选 `raw`、`hex`、`unhex`、`base64`、`unbase64`、`url`、`unurl` 或 `json`（压缩对象或数组）。`suffix` 为 `none`、`lf`、`crlf`。双向使用相同规则。
- 每帧输入和输出均限 32 KiB。每秒超过 500 帧会保护性停机。用 `relay status` 查看 `ready`、`forwarded`、`returned`、`bytes`、`dropped` 和 `lastError`。`relay clear` 清零计数。当前连接断开会停止转发。

## 数据处理

以下命令在当前窗口运行，无需先打开对应页面。支持 `call -`，在顶层添加工具名 `type` 和 `action: "run"`。需要控制权限，大文本请分段处理。

| 命令 | 输入与结果 |
| --- | --- |
| `codec run -` | 传入 `input`、`mode`（`base64`、`base64url`、`url`、`form`）、`actionMode`（`encode` 或 `decode`）和 `format`（`text` 或 `hex`）。返回 `output` 和原始字节数 `bytes` |
| `timestamp run -` | `from` 可选 `unix`、`date`、`now`。请把 `input` 写成字符串以保留纳秒精度。`unit` 取 `auto`、`s`、`ms`、`us`、`ns`。`zone` 取 `local`、`utc`、`beijing`。返回各单位的整数时间戳字符串及三种时间 |
| `regex run -` | 传入 `pattern`、`input`、可选 `flags`（默认 `g`）和 `replacement`。返回 `count`、`matches` 和替换后的 `output`。匹配位置按 UTF-16 计，最多 1000 处，超时 600 ms |

单独使用 `settings` 只返回这些工具的选项和长度，不包含输入文本、表达式或输出内容。

## 故障排查

| 现象 | 检查步骤 |
| --- | --- |
| 未发现窗口 | 确认 CLI 与主程序来自同一目录，并检查 F1 中的访问模式 |
| 提示窗口未就绪或打开超时 | 先执行 `list` 核对窗口，再检查 `initialized` 和当前弹窗。超时后先查状态再决定是否重试 |
| 已连接但没有收到 MQTT 消息 | 确认服务地址、端口、TLS 和 Client ID，再核对订阅状态、发布主题及 `messages` 中实际的 RX 记录 |
| 有原始数据但没有解析结果 | 检查模式、对端和帧边界。串口或 TCP 文本需换行，MQTT 和 UDP 可按独立消息结束 |
| 共享地址连接失败 | 检查端口和在线数。停止或重启共享后，重新获取当前地址 |

## 带宽测试与网络诊断

工具名为 `bandwidth` 和 `netdiag`。`status` 只需读取权限，`start -`、`stop`、`clear` 和 `refresh` 需要控制权限。`start -` 从标准输入读取一个 JSON 对象。也可以通过 `call -` 传入 `type`、`action` 和相同的顶层参数。

`start` 异步执行。用 `status` 查看进度，直到 `running` 为 `false`。`state` 为 `done` 时已完成，`stopped` 表示手动停止，`error` 表示失败，原因见 `error` 字段。`stop` 保留已测数据，`clear` 在停止后清空结果，`refresh` 更新 `interfaces` 中的网卡信息。

### 带宽测试

```powershell
'{"mode":"self","direction":"both","seconds":5}' | & $cli -w $w bandwidth start -
& $cli -w $w bandwidth status
```

| 参数 | 说明 |
| --- | --- |
| `mode` | 默认 `self`，使用随机端口进行本机回环测试。两端互测时，一个窗口先用 `listen` 监听，另一个窗口用 `client` 发起 |
| `host`、`port` | 监听端的本机 IPv4 地址和 TCP 端口，默认 `127.0.0.1` 和 `47631`。跨设备时两端填写相同的可信局域网地址和端口。端口为 1–65535 的整数 |
| `direction`、`seconds` | 发起端选择 `upload`、`download` 或 `both`，默认双向。时长为 1–30 秒的整数，默认 5 秒 |

仅接受回环、私有或链路本地 IPv4，双方须完成 WaveTrace 握手。监听端接收一次测试，等待连接超过 120 秒会自动关闭。自测反映本机 TCP 吞吐量。两端的上传和下载均以发起端为准。

`elapsedMs` 为测试耗时。`upBytes`、`downBytes` 为有效载荷字节数，`upMbps`、`downMbps` 为最近采样速率，`avgUp`、`avgDown` 和 `peakUp`、`peakDown` 分别为平均和峰值速率，单位均为 Mbps。`samples` 每项为 `[已用毫秒, 上传速率, 下载速率]`。

### 网络诊断

```powershell
'{"test":"dns","host":"localhost"}' | & $cli -w $w netdiag start -
& $cli -w $w netdiag status
```

`host` 只接受一个主机名或单播 IP，不含协议、端口和路径。`test` 默认 `dns`，`host` 默认 `localhost`。主机名解析和 TCP 建连分别在 5 秒后超时。

| `test` | 参数与结果 |
| --- | --- |
| `dns` | 系统解析器返回 `addresses` 和耗时 `dnsMs`，可能命中缓存。输入 IP 时跳过解析，`dnsMs` 为 `-1` |
| `ping` | 向 `target` 指定的单个 IPv4 地址发送 4 次 ICMP 请求。`pings` 的每项含 `ok` 和往返时间 `ms`。`less` 为真时，实际耗时小于显示值 |
| `tcp` | `port` 为 1–65535 的单个整数，默认 `1883`。记录 `target` 和建连耗时 `tcpMs`，随即断开，不发送业务数据 |
