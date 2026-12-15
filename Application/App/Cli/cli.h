/**
  * @file    cli.h
  * @brief   串口命令台接口（USART1，115200 8N1）
  *
  * 命令台只用于调试和现场验证：从 USART1 收一整行命令，主循环里执行并打印结果。
  * 当前命令清单见 cli.c 的 s_cmds[]（help 可打印）；每次 Cli_Task 最多执行一条命令。
  */
#ifndef __CLI_H
#define __CLI_H

#include <stdint.h>

/* 一行命令的最大字节数（含结尾 '\0'）。
   超过这个长度的整行会被丢弃并回提示，不会写穿缓冲。
   2026-12-11 由 64 提到 128：4G 调试要透传 AT+MQTTCONN 这类 70+ 字节长指令。
   注意：完整 AT 命令由驱动内部生成，CLI 主要用于短命令。 */
#define CLI_LINE_MAX      128U

/**
  * 函    数：清空行缓冲并打印命令台就绪提示
  * 参    数：无
  * 返 回 值：无
  * 注    意：在 Uart_Init 之后、主循环开始前调用。
  */
void Cli_Init(void);

/**
  * 函    数：命令台周期任务：收一行、解析、执行、打印（非阻塞）
  * 参    数：无
  * 返 回 值：无
  * 注    意：主循环每圈调用一次；内部不会等外设应答。
  */
void Cli_Task(void);

#endif /* __CLI_H */
