/**
  * 蜂鸣器底层：PC9 推挽输出，高电平响（VET6 智能节点）
  *
  * 为什么独立成模块：和 LED/按键一样属于板级外设，上层只调 On/Off/Beep，
  * 换板子只改 board_config.h 和 board.c，不动业务代码。
  *
  * 引脚和极性不再由本模块定义，改由 `board_config.h` 与 `board.c` 的 `s_outport[BEEP]`
  * 那一格（第三列 Effective_level）统一管，LED 和蜂鸣器走同一套。
  * 若现场蜂鸣器极性相反（上电一直响），把 board.c 里 BUZZ 那行的 `0` 改成 `1`。
  */
#ifndef __BUZZER_H
#define __BUZZER_H

#include <stdint.h>
#include "stdbool.h"

void Buzzer_Init(void);
void Buzzer_On(void);
void Buzzer_Off(void);
void Buzzer_Toggle(void);

/**
  * 函    数：保持蜂鸣器常响，直到显式 Buzzer_Off()/Buzzer_Init()
  * 参    数：无
  * 返 回 值：无
  * 注    意：会清掉 Buzzer_Beep() 的非阻塞节拍状态，避免定时到点后自动停。
  */
void Buzzer_Hold(void);

/**
  * 函    数：非阻塞蜂鸣 N 声
  * 参    数：on_ms 响的毫秒；off_ms 停的毫秒；times 响几次
  * 返 回 值：无
  * 注    意：主循环每轮调 Buzzer_Task() 推进；不阻塞，LED/串口照常跑。
  */
void Buzzer_Beep(uint16_t on_ms, uint16_t off_ms, uint8_t times);
void Buzzer_Task(void);

/**
  * 函    数：读取蜂鸣器当前是否在响（给节点状态上报用）
  * 返 回 值：true = 正在响；false = 停
  * 注    意：这是软件维护的状态，不用回读引脚；未初始化时恒为 false。
  *           Buzzer_On/Off/Toggle/Beep/Task 都会同步更新它。
  */
bool Buzzer_IsOn(void);

#endif /* __BUZZER_H */
