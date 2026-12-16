/**
  * 串口 AT 透传桥实现（WIFI_AT_PASSTHROUGH=1 时由 main.c 调用）
  * 逻辑等价于官方实验 7-1 的 USART1_IRQHandler ↔ USART2_IRQHandler 逐字节转发，
  * 但放在主循环、用现有环形缓冲，不在 ISR 里长时间占用。
  */
#include "uart_passthrough.h"

#include "CompetitionConfig.h"
#include "uart_app.h"

#if WIFI_AT_PASSTHROUGH

#define PT_CHUNK        16U     /* 单次每方向最多搬运字节数（115200 下约 1.4ms） */

/**
  * 函    数：进入透传桥：清掉两侧残留字节
  * 参    数：无
  * 返 回 值：无
  */
void UartPassthrough_Init(void)
{
    Uart_FlushRx(UART_Debug);
    Uart_FlushRx(UART_WIFI);
}

/**
  * 函    数：主循环转发一步：USART1 收到的 → USART2；USART2 收到的 → USART1
  * 参    数：无
  * 返 回 值：无
  * 注    意：两侧各自独立搬运，单次 ≤ PT_CHUNK；检查 Uart_Available 再读，不会空等。
  */
void UartPassthrough_Task(void)
{
    uint8_t buf[PT_CHUNK];
    uint16_t n;

    /* PC 助手 → ESP-12F */
    n = Uart_Available(UART_Debug);
    if (n > 0U)
    {
        if (n > (uint16_t)sizeof(buf))
        {
            n = (uint16_t)sizeof(buf);
        }
        n = Uart_Read(UART_Debug, buf, n);
        if (n > 0U)
        {
            Uart_Write(UART_WIFI, buf, n);
        }
    }

    /* ESP-12F → PC 助手 */
    n = Uart_Available(UART_WIFI);
    if (n > 0U)
    {
        if (n > (uint16_t)sizeof(buf))
        {
            n = (uint16_t)sizeof(buf);
        }
        n = Uart_Read(UART_WIFI, buf, n);
        if (n > 0U)
        {
            Uart_Write(UART_Debug, buf, n);
        }
    }
}

#else /* !WIFI_AT_PASSTHROUGH */

void UartPassthrough_Init(void)  { }
void UartPassthrough_Task(void)  { }

#endif /* WIFI_AT_PASSTHROUGH */
