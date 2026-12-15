/**
  * 系统节拍：1ms 单调计数，所有超时判断共用
  */
#ifndef __SYS_TICK_H
#define __SYS_TICK_H

#include <stdint.h>

void SysTick_Init(void);
uint32_t SysTick_Millis(void);

#endif /* __SYS_TICK_H */
