/**
  * @file    sys_tick.c
  * @brief   1ms SysTick 时基；同时驱动按键状态机
  */
#include "sys_tick.h"
#include "stm32f10x.h"
#include "Key.h"

static volatile uint32_t s_millis;

/**
  * 函    数：启动 1ms 系统节拍
  * 参    数：无
  * 返 回 值：无
  */
void SysTick_Init(void)
{
    s_millis = 0U;
    (void)SysTick_Config(SystemCoreClock / 1000U);
    NVIC_SetPriority(SysTick_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);
}

/**
  * 函    数：读取开机以来的毫秒数
  * 参    数：无
  * 返 回 值：毫秒计数（约 49.7 天回绕，调用方用无符号差值）
  */
uint32_t SysTick_Millis(void)
{
    return s_millis;
}

/**
  * 函    数：SysTick 中断入口
  * 说    明：只推进时基并调用按键节拍，不做任何协议解析。
  */
void SysTick_Handler(void)
{
    s_millis++;
    Key_Tick();
}
