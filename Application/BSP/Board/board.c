/**
  * @file    board.c
  * @brief   VET6 板级基础服务：GPIO 逻辑映射、1ms 时基、DWT 微秒延时和看门狗
  *
  * 设计目的：
  *   上层业务（灯、蜂鸣器、按键、喂狗）只说“亮/灭/响/不响/按下”，
  *   不关心引脚号和有效电平；换板时只改 board_config.h 的引脚定义和本文件的输出表。
  *
  * 节拍与延时：
  *   Board_Millis() 来自 SysTick 1ms 中断（sys_tick.c）；
  *   Delay_Us/Delay_Ms 用 Cortex-M3 DWT 周期计数器空转，可靠但会占 CPU，
  *   只用于复位、LCD 初始化等硬件时序，业务等待一律用 Timer_Expired/Timer_Timeout。
  *
  * 看门狗：
  *   板载 TPL5010 外部看门狗约 1s 复位；PA8(DONE) 输出 10us 高脉冲即喂狗，
  *   主循环每圈最后调用 Board_Watchdog_Feed()，任何长阻塞都会导致复位。
  */
#include "board.h"
#include "sys_tick.h"

#include <stddef.h>
#include <stdio.h>

/* 旧版 CMSIS 头没有定义 DWT，直接使用 Cortex-M3 的两个标准寄存器地址。 */
#define BOARD_DWT_CTRL          (*(volatile uint32_t *)0xE0001000UL)
#define BOARD_DWT_CYCCNT        (*(volatile uint32_t *)0xE0001004UL)
#define BOARD_DWT_CYCCNTENA     (1UL << 0)

/* 输出通道描述：引脚 + 有效电平（1=高有效，0=低有效）。 */
typedef struct
{
  GPIO_TypeDef *GPIOx;        /* 端口，例如 GPIOE */
  uint16_t GPIO_Pin;          /* 引脚掩码，例如 GPIO_Pin_13 */
  uint8_t Effective_level;    /* 逻辑 on=1 时输出的物理电平 */
} BoardPort_OUTPUT_t;

/* 输入通道描述：当前只有两个独立按键。 */
typedef struct
{
  GPIO_TypeDef *GPIOx;        /* 端口 */
  uint16_t GPIO_Pin;          /* 引脚掩码 */
  uint8_t Default_level;      /* 空闲电平（本板按键下拉，空闲为 0） */
} BoardPort_INPUT_t;

/* 输出表的下标就是 Board_OUTPUT_ch_t 枚举值：LED1=0 ... WD_FEED=4。 */
static BoardPort_OUTPUT_t s_outport[Board_OUTPUT_CH_NUM] =
{
  {LED1_GPIO_Port, LED1_Pin, 0},       /* LED1 PE13，低电平亮 */
  {LED2_GPIO_Port, LED2_Pin, 0},       /* LED2 PE14 */
  {LED3_GPIO_Port, LED3_Pin, 0},       /* LED3 PE15 */
  {BEEP_GPIO_Port, BEEP_Pin, 1},       /* BEEP PC9，高电平响 */
  {WD_FEED_GPIO_Port, WD_FEED_Pin, 1}  /* TPL5010 DONE PA8，高脉冲喂狗 */
};

/* 输入表下标就是 Board_INPUT_ch_t 枚举值：KEY1=0、KEY2=1。 */
static BoardPort_INPUT_t s_inport[Board_INPUT_CH_NUM] =
{
  {KEY1_GPIO_Port, KEY1_Pin, 0},       /* KEY1 = PC3，下拉，按下为 1 */
  {KEY2_GPIO_Port, KEY2_Pin, 0}        /* KEY2 = PC13，下拉，按下为 1 */
};

/**
  * 函    数：把若干引脚一次配置成推挽输出
  * 参    数：port 端口；pins 引脚掩码；speed 输出速度（2MHz/50MHz）
  * 返 回 值：无
  */
static void gpio_output(GPIO_TypeDef *port, uint16_t pins, GPIOSpeed_TypeDef speed)
{
  GPIO_InitTypeDef gpio;

  gpio.GPIO_Pin = pins;
  gpio.GPIO_Mode = GPIO_Mode_Out_PP;
  gpio.GPIO_Speed = speed;
  GPIO_Init(port, &gpio);
}

/**
  * 函    数：把若干引脚一次配置成输入（上拉/下拉/浮空由 mode 指定）
  * 参    数：port 端口；pins 引脚掩码；mode GPIO_Mode_IPU / IPD / IN_FLOATING
  * 返 回 值：无
  */
static void gpio_input(GPIO_TypeDef *port, uint16_t pins, GPIOMode_TypeDef mode)
{
  GPIO_InitTypeDef gpio;

  gpio.GPIO_Pin = pins;
  gpio.GPIO_Mode = mode;
  gpio.GPIO_Speed = GPIO_Speed_2MHz;
  GPIO_Init(port, &gpio);
}

/**
  * 函    数：初始化当前 VET6 板实际用到的全部 GPIO
  * 参    数：无
  * 返 回 值：无
  * 说    明：先写安全初值再切输出，保证上电没有误触发；串口复用脚由 Uart_Init 配置，
  *           ADC 输入脚由 Adc_HwInit 配成模拟输入，PA0 由 PwmLight_Init 配成复用推挽。
  */
void Board_InitPins(void)
{
  RCC_APB2PeriphClockCmd(RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOA |
                         RCC_APB2Periph_GPIOB | RCC_APB2Periph_GPIOC |
                         RCC_APB2Periph_GPIOD | RCC_APB2Periph_GPIOE, ENABLE);

  /* 初始输出电平 */
  GPIO_SetBits(GPIOE, RC522_CS_Pin | RC522_RST_Pin | LED1_Pin | LED2_Pin | LED3_Pin);
  GPIO_ResetBits(GPIOE, RC522_SCK_Pin | RC522_MOSI_Pin | WIFI_RST_Pin |
                        BLE_RST_Pin | LORA_RST_Pin | ZIGBEE_RST_Pin |
                        RST_4G_Pin | NB_RST_Pin);
  GPIO_ResetBits(GPIOB, SEL_WIFI_BLE_Pin | SEL_ZIGBEE_LORA_Pin | SEL_4G_NB_Pin |
                        FLASH_CLK_Pin | FLASH_MOSI_Pin);
  GPIO_SetBits(GPIOB, I2C2_SCL_Pin | I2C2_SDA_Pin | FLASH_CS_Pin);
  GPIO_ResetBits(GPIOA, WD_FEED_Pin);
  GPIO_ResetBits(GPIOC, LCD_RES_Pin | LCD_MOSI_Pin | LCD_CLK_Pin | BEEP_Pin);
  GPIO_SetBits(GPIOE, LED1_Pin | LED2_Pin | LED3_Pin);   /* 低有效灯先熄灭 */
  GPIO_SetBits(GPIOC, LCD_RES_Pin);
  GPIO_SetBits(GPIOD, LCD_CS2_Pin | LCD_CS1_Pin | LCD_BLK_Pin);
  GPIO_ResetBits(GPIOD, LCD_DC_Pin);

  /* 输出脚 */
  gpio_output(GPIOE, RC522_CS_Pin | RC522_SCK_Pin | RC522_MOSI_Pin | RC522_RST_Pin |
                     WIFI_RST_Pin | BLE_RST_Pin | LORA_RST_Pin | ZIGBEE_RST_Pin |
                     RST_4G_Pin | NB_RST_Pin | LED1_Pin | LED2_Pin | LED3_Pin,
               GPIO_Speed_2MHz);
  gpio_output(GPIOB, SEL_WIFI_BLE_Pin | SEL_ZIGBEE_LORA_Pin | SEL_4G_NB_Pin,
              GPIO_Speed_2MHz);
  gpio_output(GPIOB, FLASH_CS_Pin | FLASH_CLK_Pin | FLASH_MOSI_Pin, GPIO_Speed_50MHz);
  gpio_output(GPIOC, LCD_RES_Pin | LCD_MOSI_Pin | LCD_CLK_Pin, GPIO_Speed_50MHz);
  gpio_output(GPIOC, BEEP_Pin, GPIO_Speed_2MHz);
  gpio_output(GPIOA, WD_FEED_Pin, GPIO_Speed_2MHz);
  gpio_output(GPIOD, LCD_CS2_Pin | LCD_CS1_Pin | LCD_BLK_Pin | LCD_DC_Pin,
              GPIO_Speed_50MHz);

  /* 输入脚：RC522 MISO、W25Q16 MISO、LCD MISO/触摸 PEN 用上拉，
     两个板载按键按下接 VCC，所以用下拉。 */
  gpio_input(GPIOE, RC522_MISO_Pin, GPIO_Mode_IPU);
  gpio_input(GPIOB, FLASH_MISO_Pin, GPIO_Mode_IPU);
  gpio_input(GPIOD, LCD_PEN_Pin | LCD_MISO_Pin, GPIO_Mode_IPU);
  gpio_input(GPIOC, KEY1_Pin | KEY2_Pin, GPIO_Mode_IPD);

  /* I2C2 是开漏总线，外部已有上拉电阻。 */
  {
    GPIO_InitTypeDef gpio;
    gpio.GPIO_Pin = I2C2_SCL_Pin | I2C2_SDA_Pin;
    gpio.GPIO_Mode = GPIO_Mode_Out_OD;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &gpio);
  }
}

/**
  * 函    数：设置指定板级输出通道的逻辑开关
  * 参    数：ch 输出通道；on=true 表示“亮/响/有效”，false 表示“灭/静音/无效”
  * 返 回 值：无
  * 注    意：内部按输出表的 Effective_level 换算成实际 GPIO 电平，业务层不用关心极性。
  */
void Board_GPIO_WritePin(Board_OUTPUT_ch_t ch, bool on)
{
  uint8_t level;

  if (ch >= Board_OUTPUT_CH_NUM)
  {
    return;
  }
  level = (uint8_t)(on ? 1U : 0U);
  Bsp_GPIO_Write(s_outport[ch].GPIOx, s_outport[ch].GPIO_Pin,
                 (level == s_outport[ch].Effective_level) ? 1U : 0U);
}

/**
  * 函    数：翻转指定板级输出通道的物理电平
  * 参    数：ch 输出通道
  * 返 回 值：无
  * 注    意：LED1 心跳用；不论有效电平高低，翻转都能让灯状态切换。
  */
void Board_GPIO_Toggle(Board_OUTPUT_ch_t ch)
{
  if (ch >= Board_OUTPUT_CH_NUM)
  {
    return;
  }
  Bsp_GPIO_Toggle(s_outport[ch].GPIOx, s_outport[ch].GPIO_Pin);
}

/**
  * 函    数：读取板载按键引脚（原始电平，1 = 高）
  * 参    数：ch 输入通道（KEY1/KEY2）
  * 返 回 值：1 = 高电平（本板表示按下），0 = 低电平；越界返回 0
  */
uint8_t Board_GPIO_ReadPin(Board_INPUT_ch_t ch)
{
  if (ch >= Board_INPUT_CH_NUM)
  {
    return 0U;
  }
  return Bsp_GPIO_Read(s_inport[ch].GPIOx, s_inport[ch].GPIO_Pin);
}

/* ==================== DWT 微秒延时 ==================== */
static uint8_t s_dwt_ready;   /* DWT 只需使能一次 */

/**
  * 函    数：用 DWT 周期计数器空转等待指定 CPU 周期数
  * 参    数：cycles 要等待的周期数（72MHz 下 72 个周期约 1us）
  * 返 回 值：无
  * 注    意：无符号差值比较，CYCCNT 32 位回绕时也不会死循环。
  */
static void Delay_Cycles(uint32_t cycles)
{
  uint32_t start = BOARD_DWT_CYCCNT;

  while ((BOARD_DWT_CYCCNT - start) < cycles)
  {
  }
}

/**
  * 函    数：首次使用时使能 Cortex-M3 的 DWT 周期计数器
  * 参    数：无
  * 返 回 值：无
  * 注    意：先置 DEMCR.TRCENA，再清 CYCCNT、置 CTRL.CYCCNTENA；之后重复调用直接返回。
  */
static void DWT_EnsureReady(void)
{
  if (s_dwt_ready != 0U)
  {
    return;
  }
  CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
  BOARD_DWT_CYCCNT = 0U;
  BOARD_DWT_CTRL |= BOARD_DWT_CYCCNTENA;
  s_dwt_ready = 1U;
}

/**
  * 函    数：读取开机以来的毫秒数
  * 参    数：无
  * 返 回 值：由 SysTick 中断累加的 32 位毫秒计数（约 49.7 天回绕）
  */
uint32_t Board_Millis(void)
{
  return SysTick_Millis();
}

/**
  * 函    数：微秒级忙等（只用于单总线/复位等极短硬件时序）
  * 参    数：us 微秒数；按 1000us 分段，避免 cycles 乘法溢出
  * 返 回 值：无
  * 注    意：关中断状态下也可用（不依赖 SysTick 中断）；不要在业务循环里长等地用。
  */
void Delay_Us(uint32_t us)
{
  const uint32_t cycles_per_us = SystemCoreClock / 1000000U;

  DWT_EnsureReady();
  while (us > 0U)
  {
    uint32_t chunk = (us > 1000U) ? 1000U : us;

    Delay_Cycles(chunk * cycles_per_us);
    us -= chunk;
  }
}

/**
  * 函    数：毫秒级忙等（按 10ms 分段调用 Delay_Us）
  * 参    数：ms 毫秒数
  * 返 回 值：无
  * 注    意：只用于上电复位/LCD 初始化等不可省略的硬件延时；业务周期请用 Timer_*。
  */
void Delay_Ms(uint32_t ms)
{
  while (ms > 0U)
  {
    uint32_t chunk = (ms > 10U) ? 10U : ms;

    Delay_Us(chunk * 1000U);
    ms -= chunk;
  }
}

/**
  * 函    数：把定时基准重置为当前毫秒时刻
  * 参    数：last 调用方保存的时间变量（必须是 static 或结构体成员）
  * 返 回 值：无
  */
void Timer_Reset(uint32_t *last)
{
  if (last == NULL)
  {
    return;
  }
  *last = Board_Millis();
}

/**
  * 函    数：判断周期是否到点；到点则把基准推进到“当前时刻”
  * 参    数：last 时间基准；period 周期（ms）
  * 返 回 值：1=到点，0=还没到
  * 注    意：不补触发（卡顿后只触发一次）；用无符号差值，49.7 天回绕安全。
  */
uint8_t Timer_Expired(uint32_t *last, uint32_t period)
{
  uint32_t now;

  if (last == NULL)
  {
    return 0U;
  }
  now = Board_Millis();
  if ((now - *last) < period)
  {
    return 0U;
  }
  *last = now;
  return 1U;
}

/**
  * 函    数：判断距上次基准是否已超过 timeout，但不修改基准
  * 参    数：last 时间基准；timeout 超时时间（ms）
  * 返 回 值：1=已超时，0=未超时
  * 注    意：给“等回应”的状态机用（AT/MQTT/Modbus），收到回应后由调用方自己重置基准。
  */
uint8_t Timer_Timeout(uint32_t *last, uint32_t timeout)
{
  if (last == NULL)
  {
    return 0U;
  }
  return ((Board_Millis() - *last) >= timeout) ? 1U : 0U;
}

/**
  * 函    数：给 TPL5010 外部看门狗发一个 10us 高脉冲（DONE=PA8）
  * 参    数：无
  * 返 回 值：无
  * 注    意：主循环末尾每圈调用；不能放进 SysTick/定时器中断代替主循环存活检查。
  */
void Board_Watchdog_Feed(void)
{
  Board_GPIO_WritePin(WD_FEED, true);
  Delay_Us(10U);
  Board_GPIO_WritePin(WD_FEED, false);
}

/**
  * 函    数：把浮点数格式化成一位小数的字符串（如 25.3 -> "25.3"）
  * 参    数：dst 输出缓冲；cap 缓冲容量（含结尾 NUL，至少 3）；v 数值
  * 返 回 值：无
  * 注    意：先把 v*10 四舍五入成整数再拆整数/小数部分，不依赖 printf 的 %f；
  *           NaN 或超出 int32/10 量程时输出 "--"；不写越界。
  */
void Board_FmtFixed1(char *dst, uint16_t cap, float v)
{
  int32_t m;
  int32_t a;

  if ((dst == NULL) || (cap < 3U))
  {
    return;
  }
  if (v != v)
  {
    (void)snprintf(dst, (size_t)cap, "%s", "--");
    return;
  }
  if ((v > 3200000.0f) || (v < -3200000.0f))
  {
    (void)snprintf(dst, (size_t)cap, "%s", "--");
    return;
  }

  m = (int32_t)((v >= 0.0f) ? (v * 10.0f + 0.5f) : (v * 10.0f - 0.5f));
  a = (m < 0) ? -m : m;
  (void)snprintf(dst, (size_t)cap, "%s%ld.%ld",
                 (m < 0) ? "-" : "", (long)(a / 10), (long)(a % 10));
}
