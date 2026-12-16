/**
  * 串口 AT 透传桥（参照官方实验 7-1：USART1 ↔ USART2 逐字节双向转发）
  *
  * 用途：PC 串口助手经 USART1 手发 AT 指令给 ESP-12F(USART2)，模块原始应答原样回显到
  *       串口助手。用于现场手动调试 WiFi 模块（连热点、看 ERROR、手发 +++ 等）。
  *
  * 与官方的区别：官方在 USARTx_IRQHandler 里逐字节转发；本工程 ISR 只存环形缓冲，
  *   转发放在主循环的 UartPassthrough_Task() 里做（每次最多 16 字节/方向），
  *   避免在中断里干太多事，符合本工程"ISR 只收字节、主循环解析"的口径。115200 下够用。
  *
  * 只在 WIFI_AT_PASSTHROUGH=1 时编译进工程；此时 main 跳过 CLI/Role/MQTT 业务。
  */
#ifndef __UART_PASSTHROUGH_H
#define __UART_PASSTHROUGH_H

#include <stdint.h>

/** 初始化：清空两侧接收缓冲（进入透传桥前调用一次） */
void UartPassthrough_Init(void);

/** 主循环每圈调用：USART1↔USART2 双向搬运（单次 ≤16B/方向，非阻塞） */
void UartPassthrough_Task(void);

#endif /* __UART_PASSTHROUGH_H */
