# WaveTrace · FreeRTOS 采集库

将固件运行中的任务、CPU、堆栈、内核对象、调度时间轴和故障现场发到 WaveTrace 2.1.2。采集库只向外写入二进制数据，不接受来自电脑的控制命令。使用 C99，无动态分配，不依赖特定串口或调试器。

**STM32Cube HAL 工程**　请看 [STM32 串口接入](ports/stm32-hal/README.md)。模板使用 UART 中断发送，基础任务快照不需要额外的硬件定时器。其他平台请勿将 `ports/stm32-hal` 目录加入编译。

**通用接入方式**　把下面两个 C 文件加入固件工程，选择一个可靠的输出通道，在已有低优先级任务里周期调用 `WaveTrace_Poll()`。初次可以只做任务快照，确认正常后再打开调度钩子。

## 1. 加入工程

复制整个目录到固件工程，将目录加入**固件和 FreeRTOS 内核**的头文件搜索路径。通用版本只编译下表中的两个 C 文件，各编译一次。

| 文件 | 用途 |
| --- | --- |
| `wavetrace.c`、`wavetrace.h` | WTRT v1 编码、事件环形缓冲、分段发送。可独立用于其他内核 |
| `wavetrace_freertos.c`、`wavetrace_freertos.h` | FreeRTOS 采样和注册接口 |
| `wavetrace_hooks.h` | 可选。向内核接入任务切换和对象计数钩子 |
| `wavetrace_cortex_m.h` | 可选。单核 Cortex-M 中断保护和 M3、M4、M7 的 HardFault 现场保存 |

已用官方 FreeRTOS-Kernel **V10.6.2、V11.2.0** 和 GNU Arm 工具链交叉编译 Cortex-M4F 工程。内核任务、对象和事件采集也在 V11.2.0 的 Windows 模拟端口运行验证。以下接法面向单核、32 位句柄的官方内核。厂商分支需核对任务栈深度和高水位的单位。多核需另行提供跨核互斥与每核钩子，不能用单核中断屏蔽代替。

### FreeRTOSConfig.h

调整已有宏，避免重复定义。只看任务和栈最小余量时必需 `configUSE_TRACE_FACILITY`。修改后重新编译内核及所有引用其头文件的模块。

```c
#define configUSE_TRACE_FACILITY           1
#define INCLUDE_xTaskGetIdleTaskHandle     1
#define configRECORD_STACK_HIGH_ADDRESS    1

/* 可选。以板上持续运行的 1 MHz 自由计数器作为统计时钟 */
#define configGENERATE_RUN_TIME_STATS      1
#if !defined(__ASSEMBLER__) && !defined(__ASSEMBLY__)
#include <stdint.h>
#ifdef __cplusplus
extern "C"
#endif
uint32_t Board_Micros(void);
#endif
#define portCONFIGURE_TIMER_FOR_RUN_TIME_STATS()  ((void)0)
#define portGET_RUN_TIME_COUNTER_VALUE()          Board_Micros()

/* 可选。放在配置文件末尾、头文件保护宏的 #endif 之前 */
#include "wavetrace_hooks.h"
```

- `Board_Micros()` 在创建任务前就要可读。可直接读按 1 MHz 配置的 32 位硬件定时器。要求单调、常数时间、可在中断和关中断期间调用。不要等待系统节拍或获取锁。32 位微秒时间戳约 71.6 分钟回绕一次，协议支持正常回绕。已有运行统计时钟可直接沿用，和事件微秒时钟可以不同。
- 关闭 `configGENERATE_RUN_TIME_STATS` 时仍需提供事件时钟。CPU 读数需要相邻两次有效快照，整体占用还需要识别空闲任务。中断时间在内核 CPU 统计中可能计入被打断的任务，时间轴会单列显式记录的中断。
- 只要快照就省略钩子头。保留对象计数但去掉任务切换可在引入前定义 `WT_NO_SWITCH_HOOKS`。反过来用 `WT_NO_OBJECT_HOOKS`。已有其他跟踪器时先禁用冲突的宏，按头文件中的签名把 `WT_OnSwitch` 或 `WT_OnObject` 串接进现有钩子。手动接入整套对象钩子需同时定义 `WT_HAS_OBJECT_HOOKS=1`。
- 查看互斥持有者需打开 `configUSE_MUTEXES` 和 `INCLUDE_xSemaphoreGetMutexHolder`。其他对象按实际需求启用 `configUSE_RECURSIVE_MUTEXES`、`configUSE_COUNTING_SEMAPHORES` 和 `configUSE_TIMERS`。下方任务延时使用 `INCLUDE_vTaskDelay=1`。

## 2. 连接时钟和输出

下例使用单核 Cortex-M 和内核 `heap_4.c`。将 `board.h` 换成工程的 CMSIS 设备头，并实现板级时钟和发送函数。其他内存管理器可换掉 `heap_stats` 或把它设为 `NULL`。

```c
#include "board.h"
#include "FreeRTOS.h"
#include "task.h"
#include "wavetrace_freertos.h"
#include "wavetrace_cortex_m.h"

extern uint32_t Board_Micros(void);
extern size_t Board_TxTryCopy(const uint8_t *data, size_t size);

static uint32_t micros(void *user) {
    (void)user;
    return Board_Micros();
}

static size_t write_bytes(void *user, const uint8_t *data, size_t size) {
    (void)user;
    return Board_TxTryCopy(data, size);
}

static void heap_stats(void *user, uint32_t *total, uint32_t *free_now, uint32_t *min_free) {
    (void)user;
    *total = (uint32_t)configTOTAL_HEAP_SIZE;
    *free_now = (uint32_t)xPortGetFreeHeapSize();
    *min_free = (uint32_t)xPortGetMinimumEverFreeHeapSize();
}

/* 外设就绪后、开启调度器之前调用一次，检查返回值 */
int Trace_Init(void) {
    const WT_FreeRTOSConfig config = {
        { write_bytes, WT_CortexLock, WT_CortexUnlock, NULL },
        micros, heap_stats, 500000u
    };
    return WaveTrace_Init(&config);
}

/* 也可以把循环体放到已有低优先级任务中，仅允许一个发送任务 */
void Trace_Task(void *argument) {
    (void)argument;
    for (;;) {
        int result = WaveTrace_Poll();
        if (result < 0) {
            /* 交给应用记录错误，避免向同一通道插入打印文本 */
        }
        vTaskDelay(1);
    }
}
```

`Board_TxTryCopy` 必须立即返回**已复制或已发送的字节数**。返回 0 表示暂时无空间，允许部分写入。采集库保留未发送的帧尾。函数返回后不能继续引用传入的地址。

- **串口、USB CDC、TCP**　将数据复制到专用发送 FIFO，再由中断或 DMA 取走。用 DMA 时不能直接保留采集库传入的指针。无需添加换行、HEX 文本或外层封装。
- **RTT**　让目标上行通道工作在非阻塞模式，返回实际写入的字节数。若通道要求整块可容纳，限制每次请求的长度。SWO 应先由探针服务解出原始字节，不能把带前缀的文本或未经解复用的 ITM 流直接交给解码器。
- **其他内核或架构**　替换两个中断保护回调，保存并恢复原屏蔽状态。它们必须同时适用于任务切换、任务上下文和中断，不能阻塞。不要在时钟、锁、对象钩子内收发串口、分配内存、调用队列或获取互斥锁。

`WaveTrace_Poll()` 每次至多调用一次发送函数。返回 `WT_OK` 表示已排空，`WT_BUSY` 表示仍需轮询。遇到 `WT_TOO_LARGE` 检查任务数量和发送缓冲区。遇到 `WT_INVALID` 检查初始化、对象类型和参数。遇到 `WT_IO_ERROR` 检查发送函数是否返回了超出请求的长度。

采集库 2.1.2 会先完成正在发送的帧。如果每次轮询都赶上快照到期，且仍有待发事件，会在两份快照之间先发送一帧事件。此时实际快照间隔可能变长。建议轮询间隔短于快照周期，并为发送留出足够带宽。要启用此改动，请同步更新采集库并重新编译固件。

## 3. 注册对象和中断

创建任务、队列等对象后调用。注册只保存现有句柄和名字指针，不接管其生命周期。名字使用长期有效的 UTF-8 字符串，最长发送 63 字节。调用方须检查每个返回值。

```c
WaveTrace_StackBytes(controlTask, 512u * sizeof(StackType_t));
WaveTrace_Register(sampleQueue, WT_QUEUE, "IMU", 16);
WaveTrace_Register(dataReady, WT_BINARY, "Ready", 1);
WaveTrace_Register(poolSlots, WT_COUNTING, "Slots", 8);
WaveTrace_Register(busLock, WT_MUTEX, "I2C", 1);
WaveTrace_Register(fsLock, WT_RECURSIVE_MUTEX, "Flash", 1);
WaveTrace_Register(timer, WT_TIMER, "Heartbeat", 0);
```

队列填创建时的条目容量，计数信号量填最大计数。二值信号量和互斥锁的容量固定为 1。定时器显示周期、运行状态、自动重载和触发次数。对象计数从注册开始累计，以内核成功操作的钩子为准。递归锁的内部重复获取不会每次都产生底层队列事件。

任务由内核自动枚举。官方内核的栈高水位是历史最小剩余栈，采集库将其转换为字节。V11.2.0 开启高地址记录后可从栈边界推算可用区间。对齐可能减少少量字节。需要精确分配量时用 `WaveTrace_StackBytes` 指定，V10.6.2 也可这样补全总栈。

在调度前或**轮询任务**中管理注册表。删除对象前先 `WaveTrace_Unregister(handle)`，删除已标注总栈的任务前先 `WaveTrace_StackBytes(task, 0)`。跨任务删除要同步生命周期，避免采样期间释放句柄。

中断入口和所有返回路径应成对记录。使用同一个 IRQ 编号，单核的 core 填 0。

```c
WaveTrace_ISR(irq, 1, 0);
/* 执行原有中断处理 */
WaveTrace_ISR(irq, 0, 0);
```

## 4. 上报 HardFault

在故障处理器内只保存现场。不要调用 `WaveTrace_Poll`、串口驱动或内核 API。对 Cortex-M3、M4、M7 可用 `wavetrace_cortex_m.h`，其他芯片可以自行填充 `WT_Fault`。

1. 在链接脚本中准备复位保留、启动代码不清零的 RAM。使用 GCC 时可声明 `static volatile WT_CortexCrash crash __attribute__((section(".noinit")));`。确认该区为 NOLOAD，使用数据缓存时放在非缓存区。掉电或清 RAM 的复位不会保留记录。
2. 在现有故障入口的汇编序言之前，按 EXC_RETURN 第 2 位选出异常帧所在的栈指针，置位取 PSP，否则取 MSP。使用可靠的异常处理栈。将帧地址和真实可读的连续 RAM 边界传给 `WT_CortexCapture(&crash, WaveTrace_CurrentTask(), sp, ram_begin, ram_end)`。边界为左闭右开区间。不确定栈是否可读时边界均填 0，仅保存状态寄存器和 SP。之后执行项目原有的故障处理及复位流程。
3. 重启后等待输出通道和电脑接收端准备好。在轮询任务中调用 `WT_CortexRead(&crash, &fault)`，返回 1 表示存在记录。调用 `WaveTrace_ReportFault(&fault)`，若忙则先继续轮询再重试。返回 `WT_OK` 时数据仅已复制到发送缓冲，不要重复提交。继续轮询并确认底层发送完成，再写 `crash.tag = 0` 清除记录。协议没有远端确认，按项目需要保留现场副本。

PC、LR 和 xPSR 来自硬件异常帧。SP 为异常帧地址。发生压栈错误或地址越界时不读栈，相关值为 0。仅在 CFSR 中的 MMARVALID、BFARVALID 有效时解释对应地址。未启用任务切换钩子时当前任务 ID 为 0。故障包时间是重启后上报的时间，符号定位应使用发生故障时的 ELF。

## 5. 在电脑端查看

打开 **工具箱 → FreeRTOS 调试**，按数据来源选择通道，再点 **开始采集**。

- **终端接收**　先在终端连接设备，串口速率与固件保持一致。
- **RTT 直连**　填入本机探针服务输出二进制流的 TCP 端口。
- **RTT / SWO**　复用已连接的 RTT / SWO 日志通道。
- **打开录制**　读取原始 WTRT 帧组成的 `.wtrt` 文件。录制和故障现场可能包含固件地址及任务名，分享前检查内容。

普通串口日志不会提供任务状态。若只有快照没有时间轴，请检查内核是否重新编译、任务钩子是否打开。若仅缺少 CPU 或堆读数，请检查统计时钟、空闲任务句柄和堆回调。

## 6. 开销和带宽

所有编译单元需使用一致的宏值。默认静态分配，无堆申请。快照使用 `uxTaskGetSystemState`，会暂停调度并扫描栈高水位。先在非关键负载下测量开销，按实时性要求调整快照周期或停用采集。

| 宏 | 默认 | 含义 |
| --- | ---: | --- |
| `WT_MAX_TASKS` | 16 | 含空闲、定时器和采集任务，最大 128 |
| `WT_MAX_OBJECTS` | 8 | 注册对象数，最大 128 |
| `WT_TX_CAPACITY` | 2048 | 单帧缓冲字节数，范围 118 至 16402 |
| `WT_EVENT_CAPACITY` | 128 | 环形缓冲事件数，满时舍弃新事件，累计计数随下次快照上报 |
| `WT_EVENT_BATCH` | 32 | 每包事件数上限，同时受发送缓冲大小限制 |

完整快照字节数为 `42 + Σ(21 + 任务名长度) + Σ(27 + 对象名长度)`，长度按 UTF-8 字节计。每个事件占 10 字节，每包另有 18 字节。115200 bps、8N1 理论上限为 11520 字节/秒。每秒 1000 次任务切换仅切出和切入就约 20000 字节/秒，尚未计入帧头和快照。遇到丢事件先提高吞吐、缩短轮询间隔或减少追踪点。加大缓冲只适合吸收短时突发。

## WTRT v1 帧格式

所有数字为小端无符号整数。字符串为一个字节长度加最多 63 个 UTF-8 字节。未知的栈、堆或对象数值填 `0xffffffff`。任务和对象 ID 各自在一份快照内唯一，来自句柄低 32 位。内核复用地址后 ID 也可能复用。

- 包头为 ASCII `WTRT`、u8 版本 1、u8 类型、u16 负载长度（最多 16384）、u32 包序号、u32 设备微秒时钟。包尾为 u16 CRC16/Modbus，初值 `0xffff`，反射多项式 `0xa001`，覆盖包头及负载。
- 类型 1 为完整快照。依次为 5 个 u32（累计统计时钟、堆总量、当前空闲堆、最小空闲堆、累计丢事件数）、u16 任务数、u16 对象数，随后是全部任务和全部对象。
- 任务为 4 个 u32（ID、累计运行计数、总栈字节、最小空闲栈字节）、4 个 u8（状态、优先级、标志、核心）、名称。状态 0 至 5 对应运行、就绪、阻塞、挂起、已删除、未知。标志第 0 位表示空闲任务，未知核心填 255。未启用统计时钟时总计数和任务运行计数均填 0。
- 对象为 u32 ID、u8 类型、u8 标志、5 个 u32（当前值、容量、持有任务 ID、发送数、接收数）、名称。类型 1 至 6 按上方注册顺序排列。无持有者填 0。定时器的当前值为周期微秒，容量为 0，发送数为触发次数，标志第 0 和第 1 位分别表示运行、自动重载。
- 类型 2 为多个 10 字节事件。每条为 u32 微秒时钟、u32 任务 ID 或 IRQ、u8 类型（1 切入、2 切出、3 中断进入、4 中断退出）、u8 核心。
- 从 2.1.1 起，环形缓冲溢出后采集库会在丢失位置单独发送一帧类型 2 的事件，事件类型为 5，ID 字段为发送该标记时的累计丢事件数，核心为 255。此标记用于断开所有核心未配对的执行片段。若快照先于缺口标记发出，首个任务的标志第 7 位置 1，提示桌面端保留排队的有效片段。旧版桌面程序可能报告一个坏帧和缺帧。更新采集库时请将头文件与源文件一起替换并重新编译。
- 类型 3 为 9 个 u32（任务 ID、PC、LR、SP、xPSR、CFSR、HFSR、MMFAR、BFAR）及原因字符串。

**接入与任务归属**　首次快照的累计丢弃数包含接入前的历史，桌面端用它建立基线。收到缺口标记时立即更新累计值。任务 ID 复用后，早于首次确认新身份的迟到片段仅按 ID 显示，不计入新任务的耗时。故障表保留收到故障时已知的任务名，名称未知时仅显示 ID。WTRT v1 未提供任务创建时间，同名且空闲标志相同的句柄复用可能无法分辨。

**时钟连续性**　重新调用 `WT_Init` 会将包序号归零。若设备微秒时钟继续递增，桌面端按时钟增量衔接两段录制。若序号重置且时钟退回较小值，按新的设备启动时间处理。正常连续采集时支持 32 位时钟回绕。请保持相邻包头的间距短于半个时钟周期（约 35.8 分钟）。

**重启与旧版录制**　WTRT v1 没有独立的启动标识。重启首帧（序号 0）丢失时，桌面端仅在序号和设备时间均退回到前值的一半以内、序号为 1–32 且不属于正常序号回绕时暂存候选帧。连续收到 3 帧序号递增 1、时钟不倒退且内容有效的数据后，才确认新一轮采集并补录候选帧。旧包连续迟到也可能符合这一条件。如无法确认设备是否重启，请在新窗口重新采集。旧版固件只有累计丢事件数，无法还原准确的缺口位置。桌面端检测到计数变化时会舍弃上次快照后无法确认的耗时和片段。

本目录代码采用 GPL-3.0-only，详见 WaveTrace 仓库的 LICENSE。
