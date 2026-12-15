/**
  * @file    board.h
  * @brief   板级基础服务接口：GPIO 逻辑通道、时基、延时、看门狗和定点格式化
  *
  * 上层只使用这些接口，不直接碰标准库寄存器。
  * 所有输出通道的“有效电平”集中由 board.c 的输出表决定：
  *   LED1/2/3 = PE13/PE14/PE15（低电平亮）；
  *   BEEP     = PC9（高电平响）；
  *   WD_FEED  = PA8（高脉冲喂 TPL5010 外部看门狗）。
  */
#ifndef __BOARD_H
#define __BOARD_H

#include <stdint.h>
#include <stdbool.h>
#include "board_config.h"

/* 板级输出逻辑通道；数组/表的下标必须与枚举顺序一致。 */
typedef enum
{
  LED1 = 0,              /* PE13，低电平点亮 */
  LED2 = 1,              /* PE14，低电平点亮 */
  LED3 = 2,              /* PE15，低电平点亮 */
  BEEP = 3,              /* PC9，高电平静音、响时输出高 */
  WD_FEED = 4,           /* PA8：TPL5010 DONE 喂狗脉冲，高有效 */
  Board_OUTPUT_CH_NUM    /* 输出通道总数，必须放最后 */
} Board_OUTPUT_ch_t;

/* 板级输入逻辑通道。 */
typedef enum
{
  KEY1 = 0,              /* VET6 PC3，内部下拉，按下读 1 */
  KEY2 = 1,              /* VET6 PC13，内部下拉，按下读 1 */
  Board_INPUT_CH_NUM
} Board_INPUT_ch_t;

/* 初始化全部 GPIO 与安全初值（替代原 CubeMX 的 MX_GPIO_Init）。 */
void Board_InitPins(void);

/* 逻辑开关写输出通道：on=true 表示“有效”（灯亮/蜂鸣器响）。 */
void Board_GPIO_WritePin(Board_OUTPUT_ch_t ch, bool on);

/* 翻转输出通道物理电平（心跳灯用）。 */
void Board_GPIO_Toggle(Board_OUTPUT_ch_t ch);

/* 读输入通道原始电平：1=高电平，0=低电平。 */
uint8_t Board_GPIO_ReadPin(Board_INPUT_ch_t ch);

/* 开机以来的毫秒数（SysTick 1ms 中断累加，32 位回绕安全用差值法）。 */
uint32_t Board_Millis(void);

/* 忙等毫秒/微秒延时：只用于硬件时序，业务等待请用下面 Timer_*。 */
void Delay_Ms(uint32_t ms);
void Delay_Us(uint32_t us);

/* 把定时基准重置为当前时刻。 */
void Timer_Reset(uint32_t *last);

/* 周期定时：到点返回 1 并推进基准；不补触发。 */
uint8_t Timer_Expired(uint32_t *last, uint32_t period);

/* 超时判断：仅判断是否超过 timeout，不改变基准。 */
uint8_t Timer_Timeout(uint32_t *last, uint32_t timeout);

/* 给 TPL5010 外部看门狗发喂狗脉冲（主循环每圈最后调用）。 */
void Board_Watchdog_Feed(void);

/* 浮点转一位小数字符串（不依赖 printf 的 %f）：dst 至少 8 字节，cap 为总容量。 */
void Board_FmtFixed1(char *dst, uint16_t cap, float v);

#endif /* __BOARD_H */
