/* 宿主测试用的最小 board.h；测试只跑纯协议函数，不驱动 GPIO 或真实节拍。 */
#ifndef __BOARD_H
#define __BOARD_H
#include <stdint.h>
uint32_t Board_Millis(void);
uint8_t Timer_Expired(uint32_t *last, uint32_t period);
uint8_t Timer_Timeout(uint32_t *last, uint32_t timeout);
#endif
