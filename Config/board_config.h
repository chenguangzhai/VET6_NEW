/**
  * 函    数：板级引脚和串口映射的唯一配置入口
  * 说    明：硬件是 2026 版多网融合智能节点（STM32F103VET6）。
  *           业务代码不要直接写端口和引脚号；本文件只描述“哪个功能接哪个脚”，
  *           初始化、极性、复用和驱动逻辑分别放在 Board 和对应 BSP 模块。
  */
#ifndef __BOARD_CONFIG_H
#define __BOARD_CONFIG_H

#include "stm32f10x.h"
#include <stdint.h>
#include <stdbool.h>

#define BOARD_MCU_NAME       "STM32F103VET6"
#define BOARD_HSE_HZ         8000000U
#define BOARD_SYSCLK_HZ      72000000U

/* ==================== 板载指示和按键 ==================== */
#define LED1_GPIO_Port       GPIOE
#define LED1_Pin             GPIO_Pin_13
#define LED2_GPIO_Port       GPIOE
#define LED2_Pin             GPIO_Pin_14
#define LED3_GPIO_Port       GPIOE
#define LED3_Pin             GPIO_Pin_15

#define BEEP_GPIO_Port       GPIOC
#define BEEP_Pin             GPIO_Pin_9
#define WD_FEED_GPIO_Port    GPIOA
#define WD_FEED_Pin          GPIO_Pin_8

#define KEY1_GPIO_Port       GPIOC
#define KEY1_Pin             GPIO_Pin_3
#define KEY2_GPIO_Port       GPIOC
#define KEY2_Pin             GPIO_Pin_13

/* ==================== 无线模块选通和复位 ==================== */
#define SEL_WIFI_BLE_GPIO_Port    GPIOB
#define SEL_WIFI_BLE_Pin          GPIO_Pin_0
#define SEL_ZIGBEE_LORA_GPIO_Port GPIOB
#define SEL_ZIGBEE_LORA_Pin       GPIO_Pin_1
#define SEL_4G_NB_GPIO_Port       GPIOB
#define SEL_4G_NB_Pin             GPIO_Pin_2

#define WIFI_RST_GPIO_Port   GPIOE
#define WIFI_RST_Pin         GPIO_Pin_7
#define BLE_RST_GPIO_Port    GPIOE
#define BLE_RST_Pin          GPIO_Pin_8
#define LORA_RST_GPIO_Port   GPIOE
#define LORA_RST_Pin         GPIO_Pin_9
#define ZIGBEE_RST_GPIO_Port GPIOE
#define ZIGBEE_RST_Pin       GPIO_Pin_10
#define RST_4G_GPIO_Port     GPIOE
#define RST_4G_Pin           GPIO_Pin_11
#define NB_RST_GPIO_Port     GPIOE
#define NB_RST_Pin           GPIO_Pin_12

/* ==================== 模拟量、调光、RS485 ==================== */
#define ADC_LUX_PORT         GPIOC
#define ADC_LUX_Pin          GPIO_Pin_0
#define ADC_SMOKE_PORT       GPIOC
#define ADC_SMOKE_Pin        GPIO_Pin_1
#define ADC_KEY_PORT         GPIOC
#define ADC_KEY_Pin          GPIO_Pin_2
#define PWM_LIGHT_PORT       GPIOA
#define PWM_LIGHT_Pin        GPIO_Pin_0

/* ==================== 板载 W25Q16（PB12~PB15） ====================
   按原理图 p8：PB14=Flash DO（MISO），PB15=Flash DI（MOSI）；
   原理图网络名 FLASH_MOSI/FLASH_MISO 与 MCU 方向相反，这里按 MCU 角色写。 */
#define FLASH_CS_GPIO_Port   GPIOB
#define FLASH_CS_Pin         GPIO_Pin_12
#define FLASH_CLK_GPIO_Port  GPIOB
#define FLASH_CLK_Pin        GPIO_Pin_13
#define FLASH_MOSI_GPIO_Port GPIOB
#define FLASH_MOSI_Pin       GPIO_Pin_15
#define FLASH_MISO_GPIO_Port GPIOB
#define FLASH_MISO_Pin       GPIO_Pin_14

/* ==================== 软件 I2C2（PB10/PB11） ==================== */
#define I2C2_SCL_GPIO_Port   GPIOB
#define I2C2_SCL_Pin         GPIO_Pin_10
#define I2C2_SDA_GPIO_Port   GPIOB
#define I2C2_SDA_Pin         GPIO_Pin_11

/* ==================== 2.4 寸 LCD / 电阻触摸 ==================== */
#define LCD_CLK_GPIO_Port    GPIOC
#define LCD_CLK_Pin          GPIO_Pin_8
#define LCD_MOSI_GPIO_Port   GPIOC
#define LCD_MOSI_Pin         GPIO_Pin_7
#define LCD_RES_GPIO_Port    GPIOC
#define LCD_RES_Pin          GPIO_Pin_6
#define LCD_PEN_GPIO_Port    GPIOD
#define LCD_PEN_Pin          GPIO_Pin_10
#define LCD_CS2_GPIO_Port    GPIOD
#define LCD_CS2_Pin          GPIO_Pin_11
#define LCD_CS1_GPIO_Port    GPIOD
#define LCD_CS1_Pin          GPIO_Pin_12
#define LCD_MISO_GPIO_Port   GPIOD
#define LCD_MISO_Pin         GPIO_Pin_13
#define LCD_BLK_GPIO_Port    GPIOD
#define LCD_BLK_Pin          GPIO_Pin_14
#define LCD_DC_GPIO_Port     GPIOD
#define LCD_DC_Pin           GPIO_Pin_15

/* ==================== RC522（软件 SPI，PE2~PE6） ==================== */
#define RC522_CS_GPIO_Port   GPIOE
#define RC522_CS_Pin         GPIO_Pin_2
#define RC522_SCK_GPIO_Port  GPIOE
#define RC522_SCK_Pin        GPIO_Pin_3
#define RC522_MOSI_GPIO_Port GPIOE
#define RC522_MOSI_Pin       GPIO_Pin_4
#define RC522_MISO_GPIO_Port GPIOE
#define RC522_MISO_Pin       GPIO_Pin_5
#define RC522_RST_GPIO_Port  GPIOE
#define RC522_RST_Pin        GPIO_Pin_6

/* ==================== CAN1 重映射 3：PD0=RX / PD1=TX ==================== */
#define CAN_RX_GPIO_Port     GPIOD
#define CAN_RX_Pin           GPIO_Pin_0
#define CAN_TX_GPIO_Port     GPIOD
#define CAN_TX_Pin           GPIO_Pin_1

/* ==================== W5500（当前不启用，只保留引脚定义） ==================== */
#define ETH_CS_GPIO_Port     GPIOA
#define ETH_CS_Pin           GPIO_Pin_4
#define ETH_CLK_GPIO_Port    GPIOA
#define ETH_CLK_Pin          GPIO_Pin_5
#define ETH_MISO_GPIO_Port   GPIOA
#define ETH_MISO_Pin         GPIO_Pin_6
#define ETH_MOSI_GPIO_Port   GPIOA
#define ETH_MOSI_Pin         GPIO_Pin_7
#define ETH_INT_GPIO_Port    GPIOC
#define ETH_INT_Pin          GPIO_Pin_4
#define ETH_RST_GPIO_Port    GPIOC
#define ETH_RST_Pin          GPIO_Pin_5

/* ==================== 串口 ==================== */
#define BOARD_UART_DEBUG_BAUD    115200U
#define BOARD_UART_4G_BAUD       115200U
#define BOARD_UART_RS485_BAUD    9600U
#define BOARD_UART_LORA_BAUD     115200U
#define BOARD_UART_WIFI_BAUD     115200U

/* ==================== LCD 显示方向（ILI9341，同官方 lcd_init.h 的 USE_HORIZONTAL） ==================== */
/* 0/1 = 竖屏 240x320；2/3 = 横屏 320x240。
   与 2024 官方固件 lcd_init.h 的 USE_HORIZONTAL 四档一一对应：0=0x08、1=0xC8、2=0x78、3=0xA8（0x36 MADCTL）。
   改这个宏后 LCD_W/LCD_H 与初始化里的 0x36 值会自动跟着变，改完重新编译烧录。 */
#define USE_HORIZONTAL           3

/**
  * 函    数：标准库 GPIO 写电平小工具（仅给驱动内部复用）
  * 参    数：port 端口；pin 引脚掩码；high 非零输出高，0 输出低
  * 返 回 值：无
  */
static __inline void Bsp_GPIO_Write(GPIO_TypeDef *port, uint16_t pin, uint8_t high)
{
    if (high != 0U)
    {
        GPIO_SetBits(port, pin);
    }
    else
    {
        GPIO_ResetBits(port, pin);
    }
}

/**
  * 函    数：读取 GPIO 输入电平
  * 参    数：port 端口；pin 引脚掩码
  * 返 回 值：1 = 高电平，0 = 低电平
  */
static __inline uint8_t Bsp_GPIO_Read(GPIO_TypeDef *port, uint16_t pin)
{
    return (GPIO_ReadInputDataBit(port, pin) == Bit_SET) ? 1U : 0U;
}

/**
  * 函    数：翻转 GPIO 输出
  * 参    数：port 端口；pin 引脚掩码
  * 返 回 值：无
  */
static __inline void Bsp_GPIO_Toggle(GPIO_TypeDef *port, uint16_t pin)
{
    if (GPIO_ReadOutputDataBit(port, pin) == Bit_SET)
    {
        GPIO_ResetBits(port, pin);
    }
    else
    {
        GPIO_SetBits(port, pin);
    }
}

#endif /* __BOARD_CONFIG_H */
