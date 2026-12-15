/**
  * @file    Key.h
  * @brief   VET6 板载双按键事件接口（Key.c 实现）
  *
  * 硬件：KEY1 = PC3、KEY2 = PC13，内部下拉，按下接到 VCC 读高电平。
  *       另外的 PC2 是 ADC 分压按键，由 adc_key.c 单独处理，不在本模块里。
  * 事件位：Key_Tick() 在 SysTick 1ms 中断中运行，产生的事件暂存在 Key_Flag[]；
  *         Key_Check(n, 事件位) 取事件（除 KEY_HOLD 外取走即清）。
  */
#ifndef __KEY_H
#define __KEY_H

#include <stdint.h>

#define KEY_COUNT       2       /* 只有 KEY1、KEY2 两个独立 GPIO 键 */

#define KEY_1           0       /* Key_Check 的按键编号：KEY1=PC3 */
#define KEY_2           1       /* Key_Check 的按键编号：KEY2=PC13 */

#define KEY_HOLD        0x01    /* 按住期间保持为 1（取走不清） */
#define KEY_DOWN        0x02    /* 按下瞬间（上升沿） */
#define KEY_UP          0x04    /* 松开瞬间（下降沿） */
#define KEY_SINGLE      0x08    /* 单击：松手 200ms 内无第二次按下 */
#define KEY_DOUBLE      0x10    /* 双击：松手 200ms 内再次按下 */
#define KEY_LONG        0x20    /* 长按：按住满 2000ms 时置一次 */
#define KEY_REPEAT      0x40    /* 长按连发：之后每 100ms 置一次 */

/**
  * 函    数：查询并取走指定按键的一个事件位
  * 参    数：n 按键编号（KEY_1/KEY_2）；Flag 事件位（KEY_SINGLE 等）
  * 返 回 值：非 0 = 该事件存在，0 = 没有
  * 注    意：除 KEY_HOLD 外取走即清；可在主循环业务里轮询。
  */
uint8_t Key_Check(uint8_t n, uint8_t Flag);

/**
  * 函    数：按键扫描和状态机推进（SysTick_Handler 每 1ms 调用一次）
  * 参    数：无
  * 返 回 值：无
  * 注    意：每 20ms 真正读一次引脚；不要在主循环里重复调用它。
  */
void Key_Tick(void);

#endif /* __KEY_H */
