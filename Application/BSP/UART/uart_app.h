/**
  * @file    uart_app.h
  * @brief   五路串口统一接收/发送接口（UART_Debug / 4G / RS485 / LORA / WIFI）
  *
  * USART1/USART2/USART3/UART4/UART5 都走同一条环形接收通道：
  *   中断服务函数只存字节（Uart_IrqHandler），协议分帧、解析全部在主循环完成；
  *   Uart_Read/Uart_Available 消费接收缓冲，Uart_FrameReady 只查是否有新数据；
  *   Uart_Write 用轮询发送并带超时，不会无限阻塞主循环。
  */
#ifndef __UART_APP_H
#define __UART_APP_H

#include <stdint.h>
#include <stdio.h>

/* 五路串口逻辑通道编号（数组下标，不能随意改顺序）。 */
typedef enum
{
	UART_Debug = 0,   /* USART1 PA9/PA10   115200  调试日志、CLI */
	UART_4G = 1,      /* UART4  PC10/PC11  115200  4G EC600M / NB BC260Y */
	UART_RS485 = 2,   /* UART5  PC12/PD2    9600   RS485（Modbus / 0xFA 电机） */
	UART_LORA = 3,    /* USART3 PD8/PD9    115200  LoRa / ZigBee（全重映射） */
	UART_WIFI = 4,    /* USART2 PA2/PA3    115200  WiFi / BLE */
	UART_CH_NUM       /* 通道总数 */
} uart_ch_t;

#define UART_RX_BUF_SIZE    1024U   /* 每路接收环形缓冲字节数，必须是 2 的幂 */
#define UART_TX_TIMEOUT     1000U   /* 发送超时常量（当前 Uart_Write 按字节折算） */
#define UART_ECHO_DEBUG     0       /* 1=在 Uart_Read 里回显原始字节（调试用） */
#define UART_DEBUG          UART_Debug  /* printf 重定向目标通道 */

#define UART_OK             0       /* 成功 */
#define UART_ERR_PARAM      (-1)    /* 参数非法 */
#define UART_ERR_STATE      (-3)    /* 硬件/状态异常 */

/* 初始化五路串口、GPIO、中断并启动接收（返回 UART_OK）。重复调用安全。 */
int8_t   Uart_Init(void);
/* 关闭指定通道接收、清空上下文（换链路时用）。 */
void     Uart_DeInit(uart_ch_t ch);

/* 查询接收环形缓冲中未读字节数。 */
uint16_t Uart_Available(uart_ch_t ch);
/* 是否有新字节到达（只读标志，不清标志）。 */
uint8_t  Uart_FrameReady(uart_ch_t ch);
/* 从接收缓冲读最多 len 字节，推进读指针并清标志；返回实际读出字节数。 */
uint16_t Uart_Read(uart_ch_t ch, uint8_t *buf, uint16_t len);
/* 丢弃接收缓冲里未读的数据（读指针追平写指针）。 */
void     Uart_FlushRx(uart_ch_t ch);
/* 读取因读得太慢导致旧数据被覆盖的累计次数（诊断用）。 */
uint32_t Uart_GetOverflow(uart_ch_t ch);

/* 轮询发送一串字节（逐字节等 TXE、最后等 TC，均带超时上限）。 */
void     Uart_Write(uart_ch_t ch, const uint8_t *buf, uint16_t len);
/* 格式化打印到指定通道（内部 180 字节缓冲、自动截断；不要在中断里调用）。 */
void     Uart_Printf(uart_ch_t ch, const char *format, ...);
/* 不消费业务数据地把某通道收到的字节回显到调试口；每圈调一次，返回字节数。 */
uint16_t Uart_EchoPoll(uart_ch_t ch);

/* 由 stm32f10x_it.c 的具体 USARTx_IRQHandler 调用，传入对应逻辑通道。 */
void     Uart_IrqHandler(uart_ch_t ch);

#endif /* __UART_APP_H */
