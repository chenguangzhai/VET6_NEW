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
  * 函    数：非阻塞蜂鸣 N 声
  * 参    数：on_ms 响的毫秒；off_ms 停的毫秒；times 响几次
  * 返 回 值：无
  * 注    意：主循环每轮调 Buzzer_Task() 推进；不阻塞，LED/串口照常跑。
  */
void Buzzer_Beep(uint16_t on_ms, uint16_t off_ms, uint8_t times);
void Buzzer_Task(void);

#endif /* __BUZZER_H */
