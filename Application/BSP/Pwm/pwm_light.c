/**
  * @file    pwm_light.c
  * @brief   PA0(TIM2_CH1) 0~10V 调光输出，标准外设库实现
  *
  * 官方口径：TIM2 计数频率 72MHz/(71+1)=1MHz，ARR=999 -> PWM 频率 1kHz；
  *           PWM2 模式，CCR = 1000 - 亮度*10：
  *           亮度 0%  -> CCR=1000（>ARR，恒低 = 0V = 关灯）；
  *           亮度 100% -> CCR=0（恒高 = 满输出 = 最亮）。
  * 注意不要把 PWM1/PWM2 弄反，否则亮度语义整体反过来（0% 会变满亮）。
  */
#include "pwm_light.h"
#include "board.h"

#define PWM_LIGHT_CCR_FULL   1000U
#define PWM_LIGHT_STEP       10U
#define PWM_LIGHT_MAX        100U

static uint8_t s_percent;   /* 缓存当前亮度百分比（0~100），PwmLight_Get 直接返回 */

/**
  * 函    数：初始化 TIM2_CH1 PWM 输出
  * 参    数：无
  * 返 回 值：无
  * 注    意：默认输出 0% 亮度（CCR=1000 恒低），防止上电瞬间灯全亮；
  *           关闭 OC1PE 预装载让 CCR 立即生效，避免首个 PWM 周期仍用复位值 0 产生毛刺。
  */
void PwmLight_Init(void)
{
  GPIO_InitTypeDef gpio;
  TIM_TimeBaseInitTypeDef base;
  TIM_OCInitTypeDef oc;

  s_percent = 0U;

  RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_AFIO, ENABLE);
  RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);

  gpio.GPIO_Pin = PWM_LIGHT_Pin;
  gpio.GPIO_Mode = GPIO_Mode_AF_PP;
  gpio.GPIO_Speed = GPIO_Speed_50MHz;
  GPIO_Init(PWM_LIGHT_PORT, &gpio);

  TIM_DeInit(TIM2);
  base.TIM_Period = 999U;
  base.TIM_Prescaler = 71U;
  base.TIM_ClockDivision = TIM_CKD_DIV1;
  base.TIM_CounterMode = TIM_CounterMode_Up;
  base.TIM_RepetitionCounter = 0U;
  TIM_TimeBaseInit(TIM2, &base);

  oc.TIM_OCMode = TIM_OCMode_PWM2;
  oc.TIM_OutputState = TIM_OutputState_Enable;
  oc.TIM_OutputNState = TIM_OutputNState_Disable;
  oc.TIM_Pulse = PWM_LIGHT_CCR_FULL;
  oc.TIM_OCPolarity = TIM_OCPolarity_High;
  oc.TIM_OCNPolarity = TIM_OCNPolarity_High;
  oc.TIM_OCIdleState = TIM_OCIdleState_Reset;
  oc.TIM_OCNIdleState = TIM_OCNIdleState_Reset;
  TIM_OC1Init(TIM2, &oc);

  /* CCR 立即生效，避免第一个 PWM 周期仍然沿用复位值造成上电毛刺。 */
  TIM_OC1PreloadConfig(TIM2, TIM_OCPreload_Disable);
  TIM_ARRPreloadConfig(TIM2, ENABLE);
  TIM_SetCompare1(TIM2, PWM_LIGHT_CCR_FULL);
  TIM_Cmd(TIM2, ENABLE);
}

/**
  * 函    数：设置调光亮度百分比
  * 参    数：percent 0~100，超过 100 自动钳到 100
  * 返 回 值：实际生效的亮度百分比
  * 注    意：直接更新 TIM2 CCR1，不阻塞；调用前 PwmLight_Init 必须已执行。
  */
uint8_t PwmLight_Set(uint8_t percent)
{
  if (percent > PWM_LIGHT_MAX)
  {
    percent = PWM_LIGHT_MAX;
  }
  s_percent = percent;
  TIM_SetCompare1(TIM2, (uint16_t)(PWM_LIGHT_CCR_FULL - ((uint16_t)percent * PWM_LIGHT_STEP)));
  return s_percent;
}

/**
  * 函    数：读取最近一次设置的亮度百分比
  * 参    数：无
  * 返 回 值：0~100
  */
uint8_t PwmLight_Get(void)
{
  return s_percent;
}
