/**
  * @file    Key.c
  * @brief   两个板载按键的扫描、消抖与事件识别（Key_Tick 由 SysTick 每 1ms 调用一次）
  *
  * 硬件：
  *   KEY1 = PC3，KEY2 = PC13，内部下拉；按下接 VCC，读到高电平表示按下。
  *
  * 事件（位或标志，Key_Flag[n] 每一位代表一种事件，Key_Check 取走）：
  *   KEY_HOLD    按住期间一直为 1（取走后不清除）
  *   KEY_DOWN    刚按下的那一刻
  *   KEY_UP      刚松开的那一刻
  *   KEY_SINGLE  短按（松开后 200ms 内没有再次按下）
  *   KEY_DOUBLE  双击（松开后 200ms 内再次按下）
  *   KEY_LONG    长按超过 2000ms 后置位一次，之后可周期连发
  *   KEY_REPEAT  长按期间每 100ms 置位一次
  *
  * 读取方式：
  *   Key_Check(KEY_2, KEY_SINGLE) 取走并返回 1；KEY_HOLD 不会被 Key_Check 清除。
  *   引脚到逻辑通道的映射在 Application/BSP/Board/board.c，本文件不直接写端口。
  */
#include "Key.h"
#include "board.h"   /* 经 board 层读键，换底板只改 board 配置和表 */

#define KEY_PRESSED        1     /* 按下：引脚读到高电平 */
#define KEY_UNPRESSED      0     /* 松开：引脚读到低电平 */

/* 时间常数单位都是“Key_Tick 次数”，当前 SysTick = 1ms，所以等于毫秒。 */
#define KEY_TIME_DOUBLE    200   /* 松开后等多长时间没有再次按下就判短按 */
#define KEY_TIME_LONG      2000  /* 按住超过这么久判长按 */
#define KEY_TIME_REPEAT    100   /* 长按后连发事件的间隔 */

/* 每个按键一份事件标志位；位定义在 Key.h。 */
uint8_t Key_Flag[KEY_COUNT];

/**
  * 函    数：读取指定按键的当前状态（高电平按下）
  * 参    数：n 按键编号（KEY_1 / KEY_2）；越界按未按下处理
  * 返 回 值：KEY_PRESSED(1) 或 KEY_UNPRESSED(0)
  * 注    意：引脚电平由 Board_GPIO_ReadPin 返回，内部下拉、按下接 VCC。
  */
uint8_t Key_GetState(uint8_t n)
{
  if(n >= KEY_COUNT)
  {
    return KEY_UNPRESSED;
  }
  if(Board_GPIO_ReadPin((Board_INPUT_ch_t)n) != 0U)
  {
    return KEY_PRESSED;
  }
  return KEY_UNPRESSED;
}

/**
  * 函    数：查询并取走指定按键的某个事件标志
  * 参    数：n 按键编号；Flag 要查询的事件位（KEY_HOLD/KEY_DOWN/...）
  * 返 回 值：1 = 该事件存在并已返回；0 = 没有该事件
  * 注    意：除 KEY_HOLD 外，取走即清掉对应位；KEY_HOLD 是电平语义，一直保留到松开。
  */
uint8_t Key_Check(uint8_t n, uint8_t Flag)
{
	if (Key_Flag[n] & Flag)
	{
		if (Flag != KEY_HOLD)
		{
			Key_Flag[n] &= ~Flag;   /* 事件只能被取走一次 */
		}
		return 1;
	}
	return 0;
}

/**
  * 函    数：按键节拍处理（SysTick_Handler 每次进入调用一次）
  * 参    数：无
  * 返 回 值：无
  * 注    意：
  *   1) Time[] 每个节拍都递减，所以长按/连发计时是 1ms 精度；
  *   2) 实际读引脚每 20 个节拍一次（约 20ms），相当于一次软件采样；
  *   3) 每个按键的状态机 S[i]：
  *        S=0 空闲，看到按下 -> 记 2000ms 长按计时，进 S=1
  *        S=1 按住中：超过 2000ms -> 置 KEY_LONG，进 S=4 连发；
  *                     松开 -> 记 200ms 判双击，进 S=2
  *        S=2 刚松开：200ms 内再次按下 -> 置 KEY_DOUBLE，进 S=3；
  *                     200ms 内没再次按下 -> 置 KEY_SINGLE，回 S=0
  *        S=3 双击已确认：等松手回 S=0，防止重复识别
  *        S=4 长按连发：按住时每 100ms 置 KEY_REPEAT；松手回 S=0
  */
void Key_Tick(void)
{
	static uint8_t Count, i;                     /* 采样分频计数；循环变量 */
	static uint8_t CurrState[KEY_COUNT];         /* 本次采样值 */
	static uint8_t PrevState[KEY_COUNT];         /* 上次采样值，用于边沿 */
	static uint8_t S[KEY_COUNT];                 /* 每个按键的状态机状态 0~4 */
	static uint16_t Time[KEY_COUNT];             /* 每个按键的剩余计时（ms） */

	/* 每 1ms 走一格计时；所有状态都用同一个剩余时间变量。 */
	for (i = 0; i < KEY_COUNT; i ++)
	{
		if (Time[i] > 0)
		{
			Time[i] --;
		}
	}

	/* 每 20ms 才真正读一次引脚，过滤抖动。 */
	Count ++;
	if (Count >= 20)
	{
		Count = 0;

		for (i = 0; i < KEY_COUNT; i ++)
		{
			PrevState[i] = CurrState[i];
			CurrState[i] = Key_GetState(i);     /* 1=按下，0=松开 */

			/* 电平语义事件：按住时为 1，松开清掉。 */
			if (CurrState[i] == KEY_PRESSED)
			{
				Key_Flag[i] |= KEY_HOLD;
			}
			else
			{
				Key_Flag[i] &= ~KEY_HOLD;
			}

			/* 边沿语义事件：只在 0->1 / 1->0 的那个采样周期置位一次。 */
			if (CurrState[i] == KEY_PRESSED && PrevState[i] == KEY_UNPRESSED)
			{
				Key_Flag[i] |= KEY_DOWN;
			}

			if (CurrState[i] == KEY_UNPRESSED && PrevState[i] == KEY_PRESSED)
			{
				Key_Flag[i] |= KEY_UP;
			}

			/* ==== 状态机：区分单击、双击、长按、连发 ==== */
			if (S[i] == 0)
			{
				/* 空闲：按下后启动 2000ms 长按计时。 */
				if (CurrState[i] == KEY_PRESSED)
				{
					Time[i] = KEY_TIME_LONG;
					S[i] = 1;
				}
			}
			else if (S[i] == 1)
			{
				if (CurrState[i] == KEY_UNPRESSED)
				{
					/* 未到长按就松手：给 200ms 等待第二次按下。 */
					Time[i] = KEY_TIME_DOUBLE;
					S[i] = 2;
				}
				else if (Time[i] == 0)
				{
					/* 按住满 2000ms：报一次长按，然后每 100ms 报一次连发。 */
					Time[i] = KEY_TIME_REPEAT;
					Key_Flag[i] |= KEY_LONG;
					S[i] = 4;
				}
			}
			else if (S[i] == 2)
			{
				if (CurrState[i] == KEY_PRESSED)
				{
					/* 200ms 内又按下了：双击。 */
					Key_Flag[i] |= KEY_DOUBLE;
					S[i] = 3;
				}
				else if (Time[i] == 0)
				{
					/* 200ms 内没再按：判为短按单击。 */
					Key_Flag[i] |= KEY_SINGLE;
					S[i] = 0;
				}
			}
			else if (S[i] == 3)
			{
				/* 双击已识别，等松手回到空闲；期间不重复触发。 */
				if (CurrState[i] == KEY_UNPRESSED)
				{
					S[i] = 0;
				}
			}
			else if (S[i] == 4)
			{
				if (CurrState[i] == KEY_UNPRESSED)
				{
					/* 长按松手，回到空闲。 */
					S[i] = 0;
				}
				else if (Time[i] == 0)
				{
					/* 仍然按住且 100ms 到：再报一次连发。 */
					Time[i] = KEY_TIME_REPEAT;
					Key_Flag[i] |= KEY_REPEAT;
					S[i] = 4;
				}
			}
		}
	}
}
