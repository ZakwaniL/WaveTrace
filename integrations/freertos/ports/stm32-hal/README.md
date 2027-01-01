# STM32Cube + FreeRTOS 串口接入 WaveTrace 2.1.2

本模板与[通用采集库](../../README.md)一起使用。适用单核 Cortex-M、经典 STM32Cube HAL 和 FreeRTOS。以 USART2 为例，换成自己的串口即可。默认只需要一个专用的 UART 发送通道。若使用 LL、HAL2 或双核工程，需要相应调整适配层。

## 1. 先让任务表出数据

1. 在 CubeMX 打开一个空闲 UART，选择异步、115200、8 数据位、无校验、1 停止位、无流控。打开 USART 对应的 NVIC 全局中断。确认生成的 USART 中断函数调用了 `HAL_UART_IRQHandler(&huart2)`。模板用中断发送，无需 DMA，也不占用用户的发送完成回调。
2. 使用与开发板电平匹配的 USB 转 TTL 串口模块。开发板 TX 接模块 RX，GND 接 GND。已有板载虚拟串口且接到目标 UART 时可直接使用。该串口专供 WaveTrace 输出，避免启动接收、重定向 printf 或让其他任务同时发送。
3. 将整个 `integrations/freertos` 复制到工程，例如 `Middlewares/WaveTrace/`。将 `Middlewares/WaveTrace/` 和 `Middlewares/WaveTrace/ports/stm32-hal/` 加入应用与 FreeRTOS 内核的头文件搜索路径。编译 `wavetrace.c`、`wavetrace_freertos.c`、`ports/stm32-hal/wt_stm32_uart.c`，每个文件只编译一次。建议使用 C99 或更高版本。若 UART 类型未定义，请检查 `main.h` 是否包含了启用 UART 模块的 HAL 头。
4. 在 CubeMX 的 FreeRTOS 配置中启用 `configUSE_TRACE_FACILITY`，确认生成的 `FreeRTOSConfig.h` 里为 1。已有宏直接改值。如果手工维护配置，请保留 CubeMX 的用户代码区并避免重复定义。先不要包含 `wavetrace_hooks.h`。全量重新编译内核。
5. 在 `main.c` 的用户头文件区和轮询任务所在的源文件内包含适配头。根据工程布局，`main.c` 可能还需要包含 `usart.h` 来取得句柄。

```c
#include "wt_stm32_uart.h"
```

在 `main.c` 的 `USER CODE BEGIN 2` 区域，确保在 `MX_USART2_UART_Init()` 之后、创建任务和启动调度器之前调用一次。

```c
if (WT_STM32_Init(&huart2, NULL) != WT_OK) {
    Error_Handler();  /* 也可按项目要求只关闭采集 */
}
```

在一个低优先级任务的循环中周期调用。下面用 CMSIS-RTOS 的 `osDelay`，保留现有任务业务，不要在已有循环内再套无限循环。若现有任务长时间阻塞，请单建低优先级任务。原生 FreeRTOS 工程可将延时换为 `vTaskDelay(1)`，并启用 `INCLUDE_vTaskDelay`。

```c
for (;;) {
    int result = WT_STM32_Poll();
    if (result < 0) {
        /* 在这里设断点或累计错误次数，避免在采集串口打印。 */
    }
    osDelay(1);
}
```

只允许一个任务调用轮询。默认每 500 ms 产生一帧任务快照，轮询需要更频繁以发送完整数据。第一版使用 `HAL_GetTick() * 1000` 提供毫秒分辨率的时间戳，适合任务表。UART 中断使用独立的 256 字节缓冲，忙时保留帧尾等待下次调用。

打开 WaveTrace 2.1.2，终端连接对应串口，进入 **工具箱 → FreeRTOS 调试 → 终端接收 → 开始采集**。查看「解析帧」是否持续递增。普通终端里的二进制显示为乱码属正常现象，切到 HEX 可看见帧头 `57 54 52 54`。无需发送命令。

## 2. 再打开调度时间线和 CPU

- 选择该芯片实际具备的空闲 32 位定时器，配置为 1 MHz 向上计数、周期 0xFFFFFFFF，启动后保持连续运行。定时器次数按实际内核时钟计算。不要直接拿 16 位计数器作 32 位时钟。
- 假设已配置合适的 TIM2，在 `main.c` 的用户函数区域实现一个全局微秒函数。根据项目包含 `tim.h`。

```c
uint32_t Board_Micros(void) {
    return __HAL_TIM_GET_COUNTER(&htim2);
}
```

先完成定时器初始化。用下面的代码**替换**第一步的初始化调用，避免重复调用。确保调用之前已声明 `Board_Micros`。

```c
if (HAL_TIM_Base_Start(&htim2) != HAL_OK ||
    WT_STM32_Init(&huart2, Board_Micros) != WT_OK) {
    Error_Handler();
}
```

- 在 `FreeRTOSConfig.h` 最后的头文件保护 `#endif` 之前加入 `#include "wavetrace_hooks.h"`，重新编译内核即可生成调度事件。已有其他跟踪器时请先读 [采集库说明](../../README.md) 中的钩子共存说明。
- 按 [采集库说明中的配置](../../README.md#freertosconfigh) 开启 `configGENERATE_RUN_TIME_STATS` 和 `INCLUDE_xTaskGetIdleTaskHandle`，配置运行统计时钟。CubeMX 已生成运行统计钩子时可直接复用，避免重复定义。整体 CPU 至少需要两帧有效快照。
- 默认没有提供堆统计。使用 heap_4 时可按 [采集库说明](../../README.md) 在适配源文件中加入堆统计回调和相关头文件，将配置内的 `micros, NULL, 500000u` 改成 `micros, heap_stats, 500000u`。队列等内核对象需要单独登记。
- 115200、8N1 的理论上限约为每秒 11520 字节。每秒 1000 次完整任务切换仅切出和切入事件就约 20000 字节，还要加帧头和快照。启用时间线时可试 460800 或 921600，按板端和转换器实际支持情况选择。观察缺帧和丢事件，持续丢失时降低采集负荷或使用 DMA、USB CDC、RTT。

## 3. 常见情况

| 现象 | 排查 |
| --- | --- |
| 不出数据 | 串口号和波特率、TX 接线、初始化顺序、轮询任务是否运行、UART 是否专用 |
| 只出第一段数据 | 检查 UART 的 NVIC 中断和 HAL 中断处理函数。HAL 状态应在发送完成后回到 READY |
| 返回 WT_BUSY | 仍有数据待发，按原周期继续轮询 |
| 返回 WT_TOO_LARGE | 检查默认 16 个任务是否足够，包含空闲任务和定时器服务。调整 WT_MAX_TASKS 和 WT_TX_CAPACITY 时所有相关源文件的宏应一致 |
| 有任务但没有时间线 | 核对微秒时钟和切换钩子，确认内核源码已重新编译 |
| 没有 CPU、堆或内核对象 | 初级配置只保证任务快照。按上面的步骤开启统计或登记对象 |

模板用模拟的 STM32 HAL 接口做过分段、忙状态及重试测试，并用 ARM 工具链和 FreeRTOS 10.6.2、11.2.0 的头文件编译。板级时钟、引脚、中断及真实传输仍需在目标工程确认。若使用厂商提供的旧内核，请先确认启用软件定时器时能调用 `uxTimerGetReloadMode()`。

参考 [STM32F4 官方 HAL 串口驱动](https://github.com/STMicroelectronics/stm32f4xx-hal-driver/blob/master/Src/stm32f4xx_hal_uart.c)。
