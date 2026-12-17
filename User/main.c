/**
  * 函    数：VET6 标准外设库工程入口
  * 说    明：main.c 只写“先初始化什么、再循环调用什么”，具体业务在 User/role.c。
  *           比赛现场要改的角色、链路、MQTT/热点/LoRa 参数都在 User/CompetitionConfig.h；
  *           硬件引脚在 Config/board_config.h，引脚初始化在 board.c。
  *
  * 主函数调用顺序：
  *   1. 系统：SysTick 1ms 节拍 + 全部 GPIO + 五路串口
  *   2. 板载外设：PWM 调光、W25Q16、I2C2/RTC、LCD、触摸、CAN、蜂鸣器、RC522
  *   3. 公共采集：ADC1 三通道扫描 + DMA
  *   4. 业务：RadioLink 串口槽位 -> 当前角色（NODE1/NODE2/GATEWAY）-> CLI
  *   5. 主循环：依次调用各模块 Task，最后喂 TPL5010 看门狗
  *
  * 三个角色由 APP_ROLE_* 宏在编译期选择；默认 NODE1 采集节点 + LoRa。
  * 切角色/链路的 Define 见 README.md。
  */
#include "stm32f10x.h"       /* STM32F103 寄存器和标准外设库类型。 */
#include "board.h"           /* Board_InitPins、毫秒节拍、延时和喂狗。 */
#include "sys_tick.h"        /* SysTick 1ms 节拍初始化。 */
#include "uart_app.h"        /* 五路串口的初始化和统一收发接口。 */
#include "board_module.h"    /* 无线模块选通/复位接口（由 RadioLink 使用）。 */
#include "buzzer.h"          /* PC9 蜂鸣器初始化与周期任务。 */
#include "rc522.h"           /* PE2~PE6 软件 SPI 读卡器。 */
#include "cli.h"             /* USART1 命令台初始化与周期任务。 */
#include "w25q16.h"          /* PB12~PB15 板载 W25Q16 Flash。 */
#include "i2c2_bus.h"        /* PB10/PB11 软件 I2C2 总线扫描。 */
#include "rx8010.h"          /* RX8010SJ RTC 初始化与时间读取。 */
#include "lcd_ili9341.h"     /* 2.4 寸 LCD 初始化和清屏/填充。 */
#include "touch.h"           /* 电阻触摸初始化和 20ms 轮询。 */
#include "can_tja1050.h"     /* CAN1（PD0/PD1）500kbps。 */
#include "pwm_light.h"       /* PA0/TIM2_CH1 调光 PWM。 */
#include "role.h"            /* 当前角色的初始化和周期任务，以及接收回调绑定。 */
#include "adc_sensor.h"      /* ADC1 三通道扫描 + DMA 公共启动入口。 */
#include "adc_key.h"         /* PC2 ADC 按键任务（由角色层内部调用）。 */
#include "sensor.h"          /* RS485 温湿度、继电器等 Modbus 从站（角色层调用）。 */
#include "servo_motor.h"     /* 0xFA 步进电机协议（角色层调用）。 */
#include "json_util.h"       /* JSON 协议封装（角色层调用）。 */
#include "cell.h"            /* 4G/MQTT 驱动（网关角色调用）。 */
#include "rs485_bus.h"       /* UART5 RS485 单总线仲裁（角色层调用）。 */
#include "radiolink.h"       /* 三条复用串口的 owner 调度和切换状态机。 */
#include "uart_passthrough.h" /* 串口 AT 透传桥（WIFI_AT_PASSTHROUGH=1）。 */
#include <stdio.h>           /* printf 调试输出。 */

#if !WIFI_AT_PASSTHROUGH
/**
  * 函    数：LED1 心跳任务
  * 参    数：无
  * 返 回 值：无
  * 注    意：每 500ms 翻转一次 PE13（LED1 低电平点亮），主循环卡死时灯就不闪。
  */
static void Led_Heartbeat_Task(void)
{
#if !LINK_USE_BLE
    static uint32_t t_beat;

    if (Timer_Expired(&t_beat, 500U) != 0U)
    {
        Board_GPIO_Toggle(LED1);
    }
#endif
    /* LINK_USE_BLE=1：LED1 归蓝牙主从演示里的 "+LED1 ON/OFF" 控制，这里不抢着翻转。 */
}
#endif

#if BOARD_HAS_RC522
static uint8_t s_rc522_present;   /* RC522_Init() 结果：1 = 芯片在，0 = 没接/没供电 */
#endif

/**
  * 函    数：程序主入口
  * 参    数：无
  * 返 回 值：int（实际不会返回）
  */
int main(void)
{
  /* ==================== 一、系统时钟、板级引脚和串口 ==================== */
  /* NVIC 优先级分组：2 位抢占优先级 + 2 位子优先级，和原 HAL 工程一致。 */
  NVIC_PriorityGroupConfig(NVIC_PriorityGroup_2);
  /* 配置 SysTick 为 1ms 中断：提供 Board_Millis 时基并驱动按键状态机。 */
  SysTick_Init();
  /* 初始化 VET6 板用到的全部 GPIO 及初值（含 LED/蜂鸣器/按键/选通/复位脚）。 */
  Board_InitPins();
  /* 初始化 USART1/2/3、UART4、UART5，并启动五路中断接收环形缓冲。 */
  Uart_Init();
  /* 上电先喂一次 TPL5010，避免后续初始化时间偏长触发复位。 */
  Board_Watchdog_Feed();

  /* 打印固件标识，串口助手看到这行说明主函数已经开始运行。 */
  printf("\r\n===== VET6 StdPeriph =====\r\n");
  /* 打印芯片名称和系统主频，确认 SystemInit 已把时钟切到 72MHz。 */
  printf("[SYS] %s SYSCLK=%lu Hz\r\n", BOARD_MCU_NAME, (unsigned long)SystemCoreClock);

#if WIFI_AT_PASSTHROUGH
  /* ============ 串口 AT 透传模式（官方实验 7-1 口径）============
     USART1(PC 助手) ↔ USART2(ESP-12F) 逐字节双向转发，PC 直接手发 AT 看原始回应。
     此模式跳过一切业务初始化/任务（RadioLink/Role/CLI/MQTT），只留系统时钟、GPIO、
     五路串口和看门狗。改回 0 重编即为正常固件。 */
  printf("[TEST] UART AT passthrough: USART1 <-> USART2 (115200)\r\n");
  printf("[TEST] send AT in serial assistant; ESP replies show here verbatim\r\n");
  UartPassthrough_Init();
  Board_Watchdog_Feed();

  while (1)
  {
    UartPassthrough_Task();
    Board_Watchdog_Feed();
  }
#else

  /* ==================== 二、板载外设初始化 ==================== */
  /* 先初始化 PWM 调光为 0%（PA0 输出低电平，上电不闪灯）。 */
  PwmLight_Init();

  /* 下面的 BOARD_HAS_* 开关在 User/CompetitionConfig.h：本节点没接的模块直接不初始化。 */
#if BOARD_HAS_FLASH
  /* 初始化 PB12~PB15 上的 W25Q16 并读取 JEDEC ID，确认焊片能通信。 */
  if (W25Q16_Init() == 0)
  {
    printf("[FLASH] W25Q16 JEDEC=%06lX\r\n", (unsigned long)W25Q16_JedecId());
  }
  else
  {
    printf("[FLASH] W25Q16 not found (JEDEC=%06lX)\r\n", (unsigned long)W25Q16_JedecId());
  }
#endif

#if BOARD_HAS_RTC
  /* I2C2（PB10/PB11）上只有 RX8010SJ：初始化软件 I2C2 并扫描挂在上面的器件。 */
  I2C2_Init();
  {
    uint8_t found[8];
    uint8_t n;
    uint8_t i;

    n = I2C2_Scan(found, (uint8_t)sizeof(found));
    printf("[I2C2] %u device(s):", (unsigned)n);
    for (i = 0U; (i < n) && (i < (uint8_t)sizeof(found)); i++)
    {
      printf(" 0x%02X", (unsigned)found[i]);
    }
    printf("\r\n");
  }
  {
    RX8010_Time rtc;

    /* 初始化 RX8010SJ RTC；成功就读取并打印当前时间，失败不阻塞开机。 */
    if ((RX8010_Init() == 0) && (RX8010_Read(&rtc) == 0))
    {
      printf("[RTC] 20%02u-%02u-%02u %02u:%02u:%02u wd=%u\r\n",
             (unsigned)rtc.year, (unsigned)rtc.month, (unsigned)rtc.day,
             (unsigned)rtc.hour, (unsigned)rtc.minute, (unsigned)rtc.second,
             (unsigned)rtc.weekday);
    }
    else
    {
      printf("[RTC] RX8010 not found\r\n");
    }
  }
#endif

#if BOARD_HAS_LCD
  /* 初始化 ILI9341 LCD，并在左上角画一块 16x16 红色测试块。 */
  LCD_Init();
  LCD_FillRect(0, 0, 16, 16, LCD_RED);
  printf("[LCD] ILI9341 init done\r\n");
  /* LCD 初始化内部有约 440ms 复位/启动延时，完成后补喂一次狗。 */
  Board_Watchdog_Feed();
#endif

#if BOARD_HAS_TOUCH
  /* 初始化电阻触摸（CS2=PD11、PEN=PD10 与 LCD 共用 SPI）。 */
  Touch_Init();
  printf("[TOUCH] ready (CS2=PD11 PEN=PD10)\r\n");
#endif

#if BOARD_HAS_CAN
  /* 初始化 CAN1 重映射 3（PD0=RX、PD1=TX），速率 500kbps。 */
  if (CAN_BusInit() == 0)
  {
    printf("[CAN] 500kbps @ PD0/PD1 ready\r\n");
  }
  else
  {
    printf("[CAN] init failed\r\n");
  }
#endif

#if BOARD_HAS_BUZZER
  /* 初始化 PC9 蜂鸣器为空闲电平（高电平响，初始化后保持静音）。 */
  Buzzer_Init();
  printf("[APP] buzzer(PC9) ready\r\n");
#endif

#if BOARD_HAS_RC522
  /* 初始化 PE2~PE6 软件 SPI 上的 MFRC522；返回值 1=芯片在，0=没接/没供电。
     没在的话主循环就不跑 RC522_Task，省得一直空读 SPI。 */
  s_rc522_present = RC522_Init();
#endif

  /* ==================== 三、公共 ADC 采集启动 ==================== */
  /* 配置 PC0/PC1/PC2 为模拟输入，启动 ADC1 三通道连续扫描 + DMA1_Channel1。
     NODE1 用它取光照/烟雾，NODE2 用它取 PC2 ADC 按键，三个角色都要先调用。 */
  Adc_HwInit();
  printf("[ADC] CH10/CH11/CH12 scan ready\r\n");

  /* ==================== 四、无线槽位和当前角色业务初始化 ==================== */
  /* 先按编译期宏确定三条串口槽位的 owner（USART3=LoRa 或 ZigBee、UART4=4G 等），
     并把无线模块的选通/复位脚置于确定状态。 */
  RadioLink_Init();

  /* 初始化当前角色的业务模块，具体分支在 User/role.c：
     NODE1  采集节点：ADC 采样、UART5 RS485/Modbus、温湿度/继电器、LoRa 上报；
     NODE2  电机节点：PC2 ADC 按键、UART5 RS485/0xFA 步进电机、LoRa 命令/回报；
     GATEWAY 网关    ：LoRa 收节点数据、RS485 继电器、EC600M 4G/MQTT 上下行。 */
  Role_Init();
  /* Role_Init 中可能有模块握手/首次上报，进主循环前再喂一次狗。 */
  Board_Watchdog_Feed();

  /* 最后初始化 USART1 命令台（115200），之后可以输入 help 查看调试命令。 */
  Cli_Init();

  /* ==================== 五、主循环：每圈都调用，全部非阻塞 ==================== */
  /* 嵌入式程序主循环，不返回。每个 Task 只推进一点状态机，不允许死等应答，
     一圈很快走完，最后统一喂 TPL5010 看门狗。 */
  while (1)
  {
    /* 心跳灯：主循环活着时 LED1 每 500ms 翻转，卡死时会停住便于肉眼判断。 */
    Led_Heartbeat_Task();

    /* 当前角色的业务调度：
       NODE1   内部调 Adc_Sensor_Task / Modbus_Poll / Sensor_Task / LoRa_Task / 5s 上报；
       NODE2   内部调 AdcKey_Task / Rs485Bus_Poll / ServoMotor_Task / LoRa_Task / 状态回报；
       GATEWAY 内部调 Rs485Bus_Poll / Modbus_Poll / Sensor_Task / LoRa_Task / Cell_Task / 5s 发布。 */
    Role_Task();

    /* 无线槽位调度：推进复位/稳定时序，并驱动当前 owner 的 WiFi/BLE/ZigBee/NB 状态机。 */
    RadioLink_Task();

#if BOARD_HAS_RC522
    /* RC522 读卡轮询：只有初始化时读到版本的芯片才轮询（没接 = 不跑）。 */
    if (s_rc522_present != 0U)
    {
      RC522_Task();
    }
#endif

#if BOARD_HAS_TOUCH
    /* 电阻触摸轮询：每 20ms 取一次坐标并更新触摸状态。 */
    Touch_Task();
#endif

#if BOARD_HAS_BUZZER
    /* 蜂鸣器非阻塞节拍：推进 Buzzer_Beep 设定的响/停时序。 */
    Buzzer_Task();
#endif

    /* 命令台：把 USART1 收到的整行命令解析并执行（debug 调试用）。 */
    Cli_Task();

    /* 喂狗放在主循环最后：这一圈所有任务都跑完才证明系统还活着。 */
    Board_Watchdog_Feed();
  }
#endif /* WIFI_AT_PASSTHROUGH */
}
