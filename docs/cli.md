# WaveTrace CLI 接口参考

## 2.1.2 升级说明

请使用随 WaveTrace 2.1.2 安装的命令行工具。升级后，先运行 `WaveTrace-cli --version` 核对版本，再用 `WaveTrace-cli list` 获取当前窗口 ID。

- 从 2.0.x 升级会保留本机设置。`playback open` 可继续打开 2.0.x 的 WTR 录制。
- 从 1.x 升级请先[备份旧文件](release-2.0.0.md#升级前)，重新配置连接和解析规则，并用 `settings` 核对。1.x 的工程、录制和分卷索引仍需用原版本处理。

[快速上手](#快速上手) · [命令速查](#命令速查) · [访问权限](#访问权限) · [故障排查](#故障排查)

## FreeRTOS 调试

使用 `open rtos` 打开页面，`settings rtos` 查看界面和连接选项。以下命令在同一个窗口上运行。把 `$w` 设为 `list` 返回的窗口 ID，`$cli` 设为命令行程序路径。设备端接入方法见[采集库说明](../integrations/freertos/README.md)。

```powershell
& $cli -w $w open rtos
'{"source":"terminal"}' | & $cli -w $w rtos start -
& $cli -w $w rtos status
$cap = Join-Path $HOME ("capture-" + (Get-Date -Format yyyyMMdd-HHmmss) + ".wtrt")
@{path=$cap} | ConvertTo-Json -Compress | & $cli -w $w rtos record -
# 等设备运行一段时间，再结束本次录制
& $cli -w $w rtos finish
& $cli -w $w rtos stop
@{path=$cap} | ConvertTo-Json -Compress | & $cli -w $w rtos open -
'{"position":0.5}' | & $cli -w $w rtos seek -
& $cli -w $w rtos play
```

| 命令 | 参数与行为 |
| --- | --- |
| `rtos status` | 只读。返回运行、连接、录制状态，帧计数、CPU、堆、任务、内核对象、调度片段、趋势、异常及线程查询结果 |
| `rtos start -` | `source` 可选 `terminal` 复用当前终端、`rtt` 复用日志工具，或 `probe` 连接本机 TCP 服务。直连使用 `port`，默认 19021。等待 `connected` 为真并检查 `frames` 增加 |
| `rtos pause` / `resume` | 冻结或恢复实时显示。录制仍继续。离线时用 `pause` 暂停，`play` 继续 |
| `rtos record -` / `finish` | 采集中用 `path` 指定本机绝对路径，新建 .wtrt，禁止覆盖。到达 32 MiB 或 25 万帧时自动结束录制 |
| `rtos stop` / `clear` | 停止采集并结束录制，或仅清空统计。离线时清空会退出回放 |
| `rtos open -` / `play` | `path` 指定本机 .wtrt 文件绝对路径。打开后停在末帧，点击播放从头开始 |
| `rtos seek -` / `speed -` | `position` 为 0 到 1 之间的进度，`speed` 可选 0.25、0.5、1、2、4 |
| `rtos threads -` | `port` 为本机 GDB 服务端口，默认 3333。异步查询后读取 `threadText`。连接可能暂停设备，请确认目标可被中断 |

除查询外需控制权限。时间字段后缀 Us 表示微秒，堆和栈大小以字节计，CPU 为百分比。不可用的指标为 null。任务 ID、寄存器和任务名可能包含设备信息。设置查询不返回采集内容。

## 1.5.0 新增命令

[Modbus 联调](#modbus-联调) · [采样时基、触发与关联报文](#采样时基触发与关联报文) · [录制与回放](#录制与回放) · [HTTP 集合执行](#http-集合执行)

### Modbus 联调

命令带 `-` 时从标准输入读取 UTF-8 JSON 对象。使用 `-w` 指定窗口。`settings modbus` 的 `native.runtime` 包含运行状态。也可以使用 `call -`，传入 `type` 为 `modbus`、`action` 为下表子命令名的对象。

| 命令 | 用法 |
| --- | --- |
| `modbus start -` | 启动模拟从站。必填 `transport` 为 `tcp` 或 `rtu`。默认 `unit` 为 1。TCP 默认 `bind` 为 `127.0.0.1`，可显式选 `0.0.0.0`，默认 `port` 为 1502。RTU 使用当前已连接的 8 位串口。也可传入下列 set 字段。 |
| `modbus set -` | 修改从站 `delayMs`（0–60000）或 `dropEvery`（0–10000，0 关闭，1 全部丢弃）。用 `area`、`address` 与 `values` 写入模拟值。区域可选 `coils`、`discrete`、`holding`、`input`。一次最多 2000 个值。 |
| `modbus read -` | 读取本地模拟区。指定 `area`，可选零基 `address` 和 `count`，默认从 0 读 1 个值。 |
| `modbus request -` | 经已连接的串口或 TCP 发送主站请求，需 `transport`（`rtu`、`ascii` 或 `tcp`）。指定 `unit`、十进制 `function`、零基 `address` 和 `count`。写操作必须明确 `confirm` 为 true。5、6 使用 `value`，15、16 使用 `values`，22、23 使用与主站表单一致的 `args` 数组替代地址等参数。 |
| `modbus poll -` | 循环读取，参数同 request，仅允许 1–4。周期 `periodMs` 和单次超时 `timeoutMs` 均为 100–60000 ms，默认 1000。 |
| `modbus status` | 读取 `slave`、`polling`、`pending`、`last`、`stations`。主站命令受理后异步等待，检查 `last.state` 是否为 `ok`、`exception` 或 `timeout`。允许控制时读数在 `last.values`，只读状态和设置快照均隐藏应答正文。 |
| `modbus stop` / `modbus clear` | stop 停止该窗口的轮询、挂起请求及模拟从站，保留已有连接和模拟值。clear 清空站点统计。 |

在 PowerShell 中以两个独立窗口进行本机联调。建立 TCP 连接后，等 `status` 的 `ready` 变为 true 再发送请求。

```powershell
$sim = (WaveTrace-cli new | ConvertFrom-Json).window
$master = (WaveTrace-cli new | ConvertFrom-Json).window
'{"transport":"tcp","unit":1,"port":1502,"area":"holding","address":0,"values":[35,78]}' | WaveTrace-cli -w $sim modbus start -
'{"type":"channel","source":"tcp","action":"connect","config":{"host":"127.0.0.1","port":1502}}' | WaveTrace-cli -w $master call -
WaveTrace-cli -w $master status
'{"transport":"tcp","unit":1,"function":3,"address":0,"count":2,"periodMs":500,"timeoutMs":300}' | WaveTrace-cli -w $master modbus poll -
WaveTrace-cli -w $master modbus status
WaveTrace-cli -w $master modbus stop
WaveTrace-cli -w $sim modbus stop
```

### 采样时基、触发与关联报文

用 `settings scope` 读取 `tools.scope.native`。其中 `timebase` 包含时基、单位、跳过的样本数和原因，`measurements.channels` 包含频率、周期和占空比。用 `call -` 每次传入一个对象。以下命令都作用于指定窗口。

```json
{"type":"scope","action":"timebase","mode":"device","field":"ts","unit":"us"}
```

`mode` 还支持 `host` 与 `fixed`。固定采样率时传 `rate`，范围 0.001 到 100000000 Hz。设备时间戳单位支持 `s`、`ms`、`us` 和 `ns`。切换时基将重置采样和快照。终端与原始录制时间不变。

```json
{"type":"scope","action":"trigger","field":"A","mode":3,"level":1,"hysteresis":0.1,"pre":20,"post":10,"hold":true,"repeat":true,"holdoff":100}
```

`mode` 为 0 关闭、1 低于阈值、2 高于阈值、3 上升沿、4 下降沿或 5 双边沿。`hold` 决定是否保存触发快照，默认为 true。`repeat` 启用连续捕获，要求 `hold` 为 true。前后窗口 `pre`、`post` 各为 0 至 60000 ms，不可同时为零。连续触发最短间隔 `holdoff` 为 10 至 60000 ms。

| `action` | 操作 |
| --- | --- |
| `status` | 返回 `timebase`、`sampleCount`、`cursorFrame`、`triggerState`、`captures` 和 `errors` |
| `capture` | 指定快照的触发帧号 `frame`，省略时选择最近一次 |
| `locate` | 以 `frame` 定位波形，解码异常关联到相邻采样 `anchor` |
| `frame` | 按 `frame` 查主机时间 `hostMs`、采样坐标 `ms` 和原始批次号 `batch`。显式传 `"payload":true` 可读解码帧 HEX 和说明，最多预览前 4096 B。超出时 `truncated` 为 true |
| `return` | 恢复当前触发快照及触发游标 |
| `resume` | 回到采集并恢复布防 |
| `clearCaptures` | 清除快照，不清空收发记录 |

帧号由会话分配，标记和收发记录都占用编号。请读取 `captures[].frame` 或 `errors[].frame`，不要用累计采样数推算。

### 录制与回放

`playback status` 和 `settings playback` 可只读查询。其余命令需要允许操作。文件参数须为本机 `.wtr` 绝对路径，录制和导出只新建文件。请显式指定窗口，尤其是同时运行主从端时。

| 命令 | 作用 |
| --- | --- |
| `playback record PATH [size MiB\|time 秒\|none]` | 在已连接的数据源上开始录制。按大小 1–4096 MiB，按时间 1–86400 秒，`none` 关闭分卷。省略时沿用页面设置。 |
| `playback stop` | 排空写入队列，保存协议尾部状态并写完分卷索引。 |
| `playback open PATH` | 断开设备后打开首卷或指定分卷。回放期间禁止发送。 |
| `playback seek N` | 跳至第 N 条事件。第一条为 1，0 表示回到第一条之前。 |
| `playback time MS` | 按首条事件起算的非负毫秒数定位。超过结尾时停在最后一条。 |
| `playback play`、`playback pause`、`playback exit` | 播放、暂停或退出回放。 |
| `playback export PATH START END` | 导出指定范围，包括两端，允许跨卷。播放中导出会暂停。 |

`position`、`total` 表示当前位置和事件总数，`indexed` 表示是否启用时间索引，`volume`、`volumes` 表示当前卷和卷数。`timestamp`、`firstTime`、`lastTime` 使用 Unix 毫秒，`offsetMs` 为当前位置距第一条的毫秒数。`interrupted` 表示此次录制中断后已保存此前分卷，`tailPendingBytes` 是分卷录制末尾未完成帧的字节数。状态快照不包含本机文件路径或报文内容。`call -` 不接受文件操作。

```powershell
# $id 为已连接设备的独立窗口。两个输出路径须未被占用。
WaveTrace-cli -w $id playback record "D:\Lab\bench.wtr" time 300
# 等待收发数据后再停止
WaveTrace-cli -w $id playback stop
WaveTrace-cli -w $id disconnect
WaveTrace-cli -w $id playback open "D:\Lab\bench.wtr"
WaveTrace-cli -w $id playback time 1500
WaveTrace-cli -w $id playback status
# 录制至少 20 条事件后，另存第 10 到第 20 条
WaveTrace-cli -w $id playback export "D:\Lab\clip.wtr" 10 20
WaveTrace-cli -w $id playback exit
```

### HTTP 集合执行

先运行 `WaveTrace-cli -w ID http collection --dry-run FILE` 检查集合。预检需要已打开的 WaveTrace 窗口，只读取输入并检查参数，不执行脚本，也不会向目标地址发出请求。返回 `dryRun: true`、`executed: 0`、轮数和请求总数。`items` 按执行顺序列出方法、关键标记和是否含脚本，不输出地址、变量、文件、脚本正文或请求名称。

预检可以发现无效附件、重复请求头和静态 JSON 错误。没有脚本时还会检查各轮变量能否展开。脚本动态生成的值、断言和服务端响应需要实际运行才能验证。预检不会保证请求执行成功，也不能回滚已发出的请求。

用 `WaveTrace-cli -w ID http collection FILE` 执行 UTF-8 JSON 文件。将文件名换为 `-` 即可从标准输入读取。这个命令会真正发送请求，执行集合中启用的请求前脚本和响应后测试。请只运行可信集合，并先核对写入操作。编辑器里的认证信息和临时变量不会自动带入。

- 输入可以是从 HTTP 调试导出的 Postman Collection v2.1 文件、WaveTrace 请求数组，或含有 `items` 的对象。也可在对象的 `collection` 字段传入 Postman 集合，配合 `variables` 和 `rows` 使用。
- `items` 每个元素采用 [HTTP 调试](#http-调试) 中的请求格式。使用 `preScript`、`testScript` 编写脚本。将关键步骤标为 `"critical":true`，即使全局允许继续，该步失败后也会停止。上传文件须在 WaveTrace 请求中内联文件名和 Base64 数据。
- `variables` 是本次运行的环境，脚本可用 `pm.environment.set` 给后续请求传值。`rows` 每行按顺序跑完整套请求，行变量临时覆盖同名环境变量。长设备编号请用字符串。原文件和展开后的集合各限 512 KiB，最多 80 个请求、100 轮、合计 500 次。
- 默认 `stopOnFailure` 为 true。脚本或断言失败、网络错误、响应截断、HTTP 状态码不在 200–399 范围内均判为失败。请求前断言失败时不会发出该步请求。CLI 中断后不会继续派发下一步。

将下方 JSON 保存为 `check.json`，把 `base` 和路径换成自己的测试服务地址。

```json
{
  "variables": {"base": "http://127.0.0.1:8080"},
  "rows": [{"id":"000123"}, {"id":"9007199254740993"}],
  "items": [{
    "name": "读取设备信息",
    "method": "GET",
    "url": "{{base}}/device/{{id}}",
    "critical": true,
    "testScript": "pm.test('设备在线', () => pm.response.to.have.status(200))"
  }]
}
```

```powershell
WaveTrace-cli -w $id http collection --dry-run check.json
if ($LASTEXITCODE -eq 0) {
    WaveTrace-cli -w $id http collection check.json > report.json
}
$LASTEXITCODE
```

全部通过时退出码为 0。输入无效、无法连接或测试失败时返回 1。报告含 `total`、`executed`、`passed`、`failed`、`skipped` 和 `stopped`。逐条查看 `results[].tests` 中的阶段、名称、结果和错误。报告不附带报文正文或认证头。脚本自定义的名称和错误仍可能包含敏感值，分享前请核对。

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

本文适用于 WaveTrace 2.1.2。可用 `--help` 和 `tools` 核对当前版本的命令与工具。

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

以下 38 个名字可以传给 `open` 或 `settings`。名称区分大小写，用 `tools` 可获取当前版本的实际列表。

| 类别 | 名称 |
| --- | --- |
| 终端与分析 | `terminal` 终端、`scope` 波形、`axis` 姿态、`spectrum` 频谱 |
| 设备与网络 | `mqtt` 客户端、`broker` 本机 MQTT 服务、`http` HTTP 调试、`tcp` TCP 客户端和服务端、`udp` UDP、`ble` 蓝牙、`can` CAN、`hid` USB HID |
| 协议与收发 | `sender` 高级发送、`protocol` 解析设置、`crc` 校验、`modbus` Modbus、`playback` 录制与回放、`serialRate` 串口速率 |
| 开发工具 | `bytes` 字节与位、`hardware` 硬件计算、`glyph` 点阵字库、`firmware` 固件文件、`debug` STM32 烧录、`elf` ELF / MAP 分析、`traceLog` RTT / SWO 日志、`bus` 总线分析、`automation` 自动化、`eda` 元件库 |
| 工作区 | `projects` 本机配置、`catalog` 工具箱 |
| 内核调试 | `rtos` FreeRTOS 调试 |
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
| `timestamp run -` | `from` 可选 `unix`、`date`、`now`。小数和绝对值超过 `9007199254740991` 的时间戳请用字符串传入，避免 JSON 数字丢失精度，例如 `{"input":"1797575536480123456","unit":"ns"}`。`unit` 取 `auto`、`s`、`ms`、`us`、`ns`。`zone` 取 `local`、`utc`、`beijing`。返回各单位的整数时间戳字符串及三种时间 |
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
