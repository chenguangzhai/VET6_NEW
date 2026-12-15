/**
  * @file    board_module.c
  * @brief   VET6 板上三组二选一无线模块的选通脚（PB0/PB1/PB2）和复位脚（PE7~PE12）
  *
  * 硬件关系：
  *   USART2：PB0=0 选 WiFi(ESP-12F)，PB0=1 选 BLE(RC6621A)；
  *   USART3：PB1=0 选 LoRa(255MESH)，PB1=1 选 ZigBee(E18)；
  *   UART4 ：PB2=0 选 4G(EC600M)，PB2=1 选 NB-IoT(BC260Y)。
  * 每路同一时刻只能有一个模块占串口，具体切换状态机在 RadioLink 里。
  * 复位脚常态为低；复位脉冲为“拉高 width_ms 再拉低”，各模块脉宽不同。
  */
#include "board_module.h"
#include "board_config.h"
#include "board.h"

/* 只操作 PB0（WiFi/BLE 选通脚），不负责复位模块。 */
static void sel_wifi_ble(uint8_t level)
{
    Bsp_GPIO_Write(SEL_WIFI_BLE_GPIO_Port, SEL_WIFI_BLE_Pin, level);
}

/* 只操作 PB1（LoRa/ZigBee 选通脚）。 */
static void sel_zigbee_lora(uint8_t level)
{
    Bsp_GPIO_Write(SEL_ZIGBEE_LORA_GPIO_Port, SEL_ZIGBEE_LORA_Pin, level);
}

/* 只操作 PB2（4G/NB 选通脚）。 */
static void sel_4g_nb(uint8_t level)
{
    Bsp_GPIO_Write(SEL_4G_NB_GPIO_Port, SEL_4G_NB_Pin, level);
}

/**
  * 函    数：按目标模块拨动对应的一根选通脚（立即生效，不复位模块）
  * 参    数：module 目标模块，见 BoardModule_t
  * 返 回 值：无
  * 注    意：只改目标模块所在那一组，另外两组保持原样；非法枚举不操作。
  */
void Board_ModuleSelect(BoardModule_t module)
{
    switch (module)
    {
    case BOARD_MODULE_WIFI:
        sel_wifi_ble(0);   /* WIFI/BLE_EN = 0 -> WiFi */
        break;
    case BOARD_MODULE_BLE:
        sel_wifi_ble(1);   /* 1 -> 蓝牙（ble.c:16） */
        break;

    case BOARD_MODULE_LORA:
        sel_zigbee_lora(0); /* 0 -> LoRa */
        break;
    case BOARD_MODULE_ZIGBEE:
        sel_zigbee_lora(1); /* 1 -> ZigBee */
        break;

    case BOARD_MODULE_4G:
        sel_4g_nb(0);       /* 0 -> 4G */
        break;
    case BOARD_MODULE_NB:
        sel_4g_nb(1);       /* 1 -> NB-IoT */
        break;

    default:
        break;
    }
}

/**
  * 函    数：给一个复位脚发一次高脉冲（阻塞延时版，仅上电初始化时用）
  * 参    数：port 复位脚端口；pin 引脚；width_ms 高电平保持时间（ms）
  * 返 回 值：无
  * 注    意：正常运行时 RadioLink 用非阻塞状态机自己发复位脉冲，不调用本函数，
  *           以免在主循环里 Delay_Ms 卡住其他任务。
  *
  * 各模块官方复位脉宽：
  *   WiFi 200ms、BLE 500ms、LoRa 50ms、ZigBee 20ms、4G 50ms、NB 50ms。
  */
static void pulse_reset(GPIO_TypeDef *port, uint16_t pin, uint16_t width_ms)
{
    Bsp_GPIO_Write(port, pin, 1U);
    Delay_Ms(width_ms);
    Bsp_GPIO_Write(port, pin, 0U);
}

/**
  * 函    数：根据模块枚举发一次对应宽度的复位脉冲
  * 参    数：module 目标模块
  * 返 回 值：无
  */
void Board_ModuleReset(BoardModule_t module)
{
    switch (module)
    {
    case BOARD_MODULE_WIFI:
        pulse_reset(WIFI_RST_GPIO_Port, WIFI_RST_Pin, 200);
        break;
    case BOARD_MODULE_BLE:
        pulse_reset(BLE_RST_GPIO_Port, BLE_RST_Pin, 500);
        break;
    case BOARD_MODULE_LORA:
        pulse_reset(LORA_RST_GPIO_Port, LORA_RST_Pin, 50);
        break;
    case BOARD_MODULE_ZIGBEE:
        pulse_reset(ZIGBEE_RST_GPIO_Port, ZIGBEE_RST_Pin, 20);
        break;
    case BOARD_MODULE_4G:
        pulse_reset(RST_4G_GPIO_Port, RST_4G_Pin, 50);
        break;
    case BOARD_MODULE_NB:
        pulse_reset(NB_RST_GPIO_Port, NB_RST_Pin, 50);
        break;
    default:
        break;
    }
}

/**
  * 函    数：把所有无线复位脚拉低（不复位），选通脚恢复到 WiFi / LoRa / 4G
  * 参    数：无
  * 返 回 值：无
  * 注    意：上电或 RadioLink_Init 开始时调用，保证模块处于已知初始状态。
  */
void Board_ModuleSafeDefault(void)
{
    /* 复位脚全低（不复位），三组选择回到 WiFi / LoRa / 4G。 */
    Bsp_GPIO_Write(WIFI_RST_GPIO_Port,   WIFI_RST_Pin,   0U);
    Bsp_GPIO_Write(BLE_RST_GPIO_Port,    BLE_RST_Pin,    0U);
    Bsp_GPIO_Write(LORA_RST_GPIO_Port,   LORA_RST_Pin,   0U);
    Bsp_GPIO_Write(ZIGBEE_RST_GPIO_Port, ZIGBEE_RST_Pin, 0U);
    Bsp_GPIO_Write(RST_4G_GPIO_Port,     RST_4G_Pin,     0U);
    Bsp_GPIO_Write(NB_RST_GPIO_Port,     NB_RST_Pin,     0U);

    sel_wifi_ble(0);
    sel_zigbee_lora(0);
    sel_4g_nb(0);
}
