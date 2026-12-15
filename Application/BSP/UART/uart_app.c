/**
  * @file    uart_app.c
  * @brief   五路串口统一驱动（标准外设库）：中断收字节进环形缓冲，发送走轮询
  *
  * 通道与硬件：
  *   UART_Debug = USART1 PA9/PA10  115200  调试日志 + CLI 命令输入
  *   UART_4G    = UART4  PC10/PC11 115200  4G EC600M / NB BC260Y
  *   UART_RS485 = UART5  PC12/PD2   9600   RS485（Modbus / 0xFA 电机）
  *   UART_LORA  = USART3 PD8/PD9  115200   LoRa / ZigBee（串口全重映射）
  *   UART_WIFI  = USART2 PA2/PA3   115200  WiFi / BLE
  *
  * 接收模型：
  *   每个通道一个 1024 字节环形缓冲，USARTx_IRQHandler -> Uart_IrqHandler(ch)；
  *   ISR 只把 DR 的字节写入 buf，不做协议解析；wr_total/rd_total 是单调递增的
  *   累计计数，用差值计算已收/未读字节，天然回绕安全；读走后 idle_flag 清零。
  * 发送模型：
  *   Uart_Write 轮询 TXE/TC，并给每字节最多 2~4ms 的等待上限，防止外设异常时死等
  *   导致 TPL5010 看门狗复位。发送不是中断/DMA，所以业务层不要一次发送超大块。
  * 调用约定：
  *   Uart_Init() 必须在任何 Uart_Write/Read/Printf 之前调用（main 已先调用）。
  */
#include "uart_app.h"
#include "board.h"
#include "board_config.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if ((UART_RX_BUF_SIZE & (UART_RX_BUF_SIZE - 1U)) != 0U)
#error "UART_RX_BUF_SIZE 必须是 2 的幂"
#endif

/* 每路串口的只读硬件描述表：外设基址、中断号、默认波特率。 */
typedef struct
{
    USART_TypeDef *USARTx;      /* USART1/2/3、UART4/5 寄存器基址 */
    IRQn_Type irqn;             /* 对应的 NVIC 中断号 */
    uint32_t baud;              /* 波特率，来自 board_config.h */
} UartHw_t;

/* 每路串口的运行期上下文，全部静态分配，不使用堆。 */
typedef struct
{
    uint8_t  buf[UART_RX_BUF_SIZE]; /* 环形接收缓冲，下标 = 累计计数 & (SIZE-1) */
    volatile uint32_t wr_total;     /* ISR 累计写入字节数（只增不减） */
    uint32_t rd_total;              /* 应用层累计读走字节数 */
    uint32_t echo_total;            /* 回显专用读游标，不消费业务读取进度 */
    volatile uint8_t  idle_flag;    /* 收到新字节后置 1，供 Uart_FrameReady 查询 */
    volatile uint32_t overflow;     /* 环形缓冲被覆盖的次数（诊断用） */
    uint8_t  inited;                /* 该通道是否已初始化 */
} UartPort_t;

static const UartHw_t s_hw[UART_CH_NUM] =
{
    {USART1, USART1_IRQn, BOARD_UART_DEBUG_BAUD},
    {UART4,  UART4_IRQn,  BOARD_UART_4G_BAUD},
    {UART5,  UART5_IRQn,  BOARD_UART_RS485_BAUD},
    {USART3, USART3_IRQn, BOARD_UART_LORA_BAUD},
    {USART2, USART2_IRQn, BOARD_UART_WIFI_BAUD},
};

static UartPort_t s_port[UART_CH_NUM];

/**
  * 函    数：按逻辑通道号取对应的串口上下文
  * 参    数：ch 逻辑通道（UART_Debug ... UART_WIFI）
  * 返 回 值：通道指针；通道号非法（大于等于 UART_CH_NUM）返回 NULL
  */
static UartPort_t *Uart_At(uart_ch_t ch)
{
    if (ch >= UART_CH_NUM)
    {
        return NULL;
    }
    return &s_port[ch];
}

/**
  * 函    数：把一个 TX 引脚配成复用推挽输出（串口发送）
  * 参    数：port 端口；pin 引脚掩码
  * 返 回 值：无
  */
static void uart_gpio_tx(GPIO_TypeDef *port, uint16_t pin)
{
    GPIO_InitTypeDef gpio;

    gpio.GPIO_Pin = pin;
    gpio.GPIO_Mode = GPIO_Mode_AF_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(port, &gpio);
}

/**
  * 函    数：把一个 RX 引脚配成浮空输入（串口接收）
  * 参    数：port 端口；pin 引脚掩码
  * 返 回 值：无
  */
static void uart_gpio_rx(GPIO_TypeDef *port, uint16_t pin)
{
    GPIO_InitTypeDef gpio;

    gpio.GPIO_Pin = pin;
    gpio.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(port, &gpio);
}

/**
  * 函    数：配置一路 USART 的寄存器、波特率、接收中断和 NVIC
  * 参    数：ch 逻辑通道
  * 返 回 值：无
  * 注    意：统一配置 8N1、无流控、收发使能、只开 RXNE 中断。
  */
static void uart_hw_config(uart_ch_t ch)
{
    USART_InitTypeDef usart;
    NVIC_InitTypeDef nvic;
    USART_TypeDef *u = s_hw[ch].USARTx;

    USART_DeInit(u);
    usart.USART_BaudRate = s_hw[ch].baud;
    usart.USART_WordLength = USART_WordLength_8b;
    usart.USART_StopBits = USART_StopBits_1;
    usart.USART_Parity = USART_Parity_No;
    usart.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    usart.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(u, &usart);

    USART_ITConfig(u, USART_IT_RXNE, ENABLE);
    USART_Cmd(u, ENABLE);

    nvic.NVIC_IRQChannel = s_hw[ch].irqn;
    nvic.NVIC_IRQChannelPreemptionPriority = 1U;
    nvic.NVIC_IRQChannelSubPriority = 0U;
    nvic.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&nvic);
}

/**
  * 函    数：初始化五路串口及 GPIO/中断
  * 参    数：无
  * 返 回 值：UART_OK
  * 注    意：USART3 必须全重映射到 PD8/PD9；UART5 的 TX=PC12、RX=PD2 是不同端口。
  *           重复调用时已初始化的通道不会重新清零，避免丢掉未读数据。
  */
int8_t Uart_Init(void)
{
    uint8_t i;

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA | RCC_APB2Periph_GPIOB |
                           RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD |
                           RCC_APB2Periph_AFIO | RCC_APB2Periph_USART1, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART2 | RCC_APB1Periph_USART3 |
                           RCC_APB1Periph_UART4 | RCC_APB1Periph_UART5, ENABLE);

    /* USART1: PA9=TX, PA10=RX */
    uart_gpio_tx(GPIOA, GPIO_Pin_9);
    uart_gpio_rx(GPIOA, GPIO_Pin_10);

    /* USART2: PA2=TX, PA3=RX */
    uart_gpio_tx(GPIOA, GPIO_Pin_2);
    uart_gpio_rx(GPIOA, GPIO_Pin_3);

    /* USART3 全重映射: PD8=TX, PD9=RX */
    GPIO_PinRemapConfig(GPIO_FullRemap_USART3, ENABLE);
    uart_gpio_tx(GPIOD, GPIO_Pin_8);
    uart_gpio_rx(GPIOD, GPIO_Pin_9);

    /* UART4: PC10=TX, PC11=RX */
    uart_gpio_tx(GPIOC, GPIO_Pin_10);
    uart_gpio_rx(GPIOC, GPIO_Pin_11);

    /* UART5: PC12=TX, PD2=RX */
    uart_gpio_tx(GPIOC, GPIO_Pin_12);
    uart_gpio_rx(GPIOD, GPIO_Pin_2);

    for (i = 0U; i < (uint8_t)UART_CH_NUM; i++)
    {
        if (s_port[i].inited == 0U)
        {
            memset(&s_port[i], 0, sizeof(UartPort_t));
            uart_hw_config((uart_ch_t)i);
            s_port[i].inited = 1U;
        }
    }
    return UART_OK;
}

/**
  * 函    数：关闭一个通道的接收中断并清空该通道上下文
  * 参    数：ch 逻辑通道
  * 返 回 值：无
  */
void Uart_DeInit(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);

    if (p == NULL)
    {
        return;
    }
    USART_ITConfig(s_hw[ch].USARTx, USART_IT_RXNE, DISABLE);
    NVIC_DisableIRQ(s_hw[ch].irqn);
    memset(p, 0, sizeof(UartPort_t));
}

/**
  * 函    数：查询通道中还有多少未读字节
  * 参    数：ch 逻辑通道
  * 返 回 值：可读字节数（最多 UART_RX_BUF_SIZE），通道非法返回 0
  */
uint16_t Uart_Available(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);
    uint32_t avail;

    if ((p == NULL) || (p->inited == 0U))
    {
        return 0U;
    }
    avail = p->wr_total - p->rd_total;
    if (avail > UART_RX_BUF_SIZE)
    {
        avail = UART_RX_BUF_SIZE;
    }
    return (uint16_t)avail;
}

/**
  * 函    数：从接收环形缓冲读取最多 len 个字节并推进读指针
  * 参    数：ch 逻辑通道；buf 输出缓冲；len 最多读多少字节
  * 返 回 值：实际读出字节数，0 = 没数据/参数非法
  * 注    意：这是字节流接口，不保证读出的是完整协议帧；读出后会清 idle_flag。
  */
uint16_t Uart_Read(uart_ch_t ch, uint8_t *buf, uint16_t len)
{
    UartPort_t *p = Uart_At(ch);
    uint32_t avail;
    uint32_t rd;
    uint32_t i;

    if ((p == NULL) || (p->inited == 0U) || (buf == NULL) || (len == 0U))
    {
        return 0U;
    }
    avail = p->wr_total - p->rd_total;
    if (avail > UART_RX_BUF_SIZE)
    {
        avail = UART_RX_BUF_SIZE;
    }
    if (avail > (uint32_t)len)
    {
        avail = len;
    }
    if (avail == 0U)
    {
        return 0U;
    }

    rd = p->rd_total;
    for (i = 0U; i < avail; i++)
    {
        buf[i] = p->buf[(rd + i) & (UART_RX_BUF_SIZE - 1U)];
    }
    p->rd_total = rd + avail;
    p->idle_flag = 0U;
    return (uint16_t)avail;
}

/**
  * 函    数：查询该通道最近是否有新字节到达
  * 参    数：ch 逻辑通道
  * 返 回 值：1 = 有新数据可读，0 = 无数据/通道未初始化
  * 注    意：只读不清，清标志由 Uart_Read/Uart_FlushRx 完成。
  */
uint8_t Uart_FrameReady(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);

    return ((p != NULL) && (p->inited != 0U) && (p->idle_flag != 0U)) ? 1U : 0U;
}

/**
  * 函    数：丢弃接收缓冲里尚未读取的全部数据
  * 参    数：ch 逻辑通道
  * 返 回 值：无
  * 注    意：读指针直接追上写指针，不提前关中断，也不清缓冲内容。
  */
void Uart_FlushRx(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);

    if (p == NULL)
    {
        return;
    }
    p->rd_total = p->wr_total;
    p->idle_flag = 0U;
}

/**
  * 函    数：读取该通道因应用层读取太慢导致旧数据被覆盖的累计次数
  * 参    数：ch 逻辑通道
  * 返 回 值：溢出次数；0 表示从未覆盖
  */
uint32_t Uart_GetOverflow(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);

    return (p == NULL) ? 0U : p->overflow;
}

/**
  * 函    数：轮询发送一串数据
  * 参    数：ch 逻辑通道；buf 要发送的数据；len 字节数
  * 返 回 值：无
  * 说    明：每字节等 TXE，最后一个字节发完再等 TC；等待有超时上限，避免卡死。
  *           不使用 DMA，避免和接收环形队列争外设；仅允许主循环上下文调用。
  */
void Uart_Write(uart_ch_t ch, const uint8_t *buf, uint16_t len)
{
    USART_TypeDef *u;
    uint16_t i;

    if ((ch >= UART_CH_NUM) || (buf == NULL) || (len == 0U))
    {
        return;
    }
    if (s_port[ch].inited == 0U)
    {
        return;
    }
    u = s_hw[ch].USARTx;

    for (i = 0U; i < len; i++)
    {
        uint32_t t0 = Board_Millis();
        uint32_t limit = (s_hw[ch].baud <= 19200U) ? 4U : 2U;

        while (USART_GetFlagStatus(u, USART_FLAG_TXE) == RESET)
        {
            if ((Board_Millis() - t0) > limit)
            {
                return;
            }
        }
        USART_SendData(u, buf[i]);
    }

    {
        uint32_t t0 = Board_Millis();
        uint32_t limit = (s_hw[ch].baud <= 19200U) ? 4U : 2U;

        while (USART_GetFlagStatus(u, USART_FLAG_TC) == RESET)
        {
            if ((Board_Millis() - t0) > limit)
            {
                return;
            }
        }
    }
}

/**
  * 函    数：格式化打印到指定串口（类似 printf，但输出可指定通道）
  * 参    数：ch 逻辑通道；format printf 格式串；... 可变参数
  * 返 回 值：无
  * 注    意：内部用 180 字节栈缓冲 + vsnprintf，超过会自动截断；不要在中断里使用。
  */
void Uart_Printf(uart_ch_t ch, const char *format, ...)
{
    char text[180];
    va_list args;

    if ((ch >= UART_CH_NUM) || (format == NULL))
    {
        return;
    }
    va_start(args, format);
    (void)vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    Uart_Write(ch, (const uint8_t *)text, (uint16_t)strlen(text));
}

/**
  * 函    数：把某通道收到的数据“窥视”一份转发到调试串口（不消费业务接收）
  * 参    数：ch 要监听的逻辑通道（UART_Debug 本身会被跳过）
  * 返 回 值：本次转发的字节数；0 = 没有新数据
  * 注    意：使用独立 echo_total 游标，每轮主循环调用一次即可，用于现场抓 AT 交互。
  */
uint16_t Uart_EchoPoll(uart_ch_t ch)
{
    uint8_t buf[64];
    UartPort_t *p = Uart_At(ch);
    uint32_t avail;
    uint32_t rd;
    uint16_t n;

    if ((p == NULL) || (ch == UART_Debug) || (p->inited == 0U))
    {
        return 0U;
    }
    avail = p->wr_total - p->echo_total;
    if (avail > UART_RX_BUF_SIZE)
    {
        p->echo_total = p->wr_total - UART_RX_BUF_SIZE;
        avail = UART_RX_BUF_SIZE;
    }
    if (avail > sizeof(buf))
    {
        avail = sizeof(buf);
    }
    if (avail == 0U)
    {
        return 0U;
    }

    rd = p->echo_total;
    for (n = 0U; n < avail; n++)
    {
        buf[n] = p->buf[(rd + n) & (UART_RX_BUF_SIZE - 1U)];
    }
    p->echo_total += avail;
    Uart_Write(UART_Debug, buf, (uint16_t)avail);
    return (uint16_t)avail;
}

/**
  * 函    数：五路串口中断的公共处理（由 stm32f10x_it.c 的 USARTx_IRQHandler 调用）
  * 参    数：ch 发生中断的逻辑通道
  * 返 回 值：无
  * 说    明：读 SR 再读 DR 同时清 RXNE/ORE，把数据写入本通道环形缓冲并置 idle_flag。
  *           这里只做存字节，协议解析全部留给主循环。
  */
void Uart_IrqHandler(uart_ch_t ch)
{
    UartPort_t *p = Uart_At(ch);
    USART_TypeDef *u;
    uint16_t data;

    if ((p == NULL) || (p->inited == 0U))
    {
        return;
    }
    u = s_hw[ch].USARTx;
    if ((USART_GetFlagStatus(u, USART_FLAG_RXNE) == RESET) &&
        (USART_GetFlagStatus(u, USART_FLAG_ORE) == RESET))
    {
        return;
    }
    data = USART_ReceiveData(u);   /* 读 SR 后再读 DR，同时清 RXNE/ORE */

    p->buf[p->wr_total & (UART_RX_BUF_SIZE - 1U)] = (uint8_t)data;
    p->wr_total++;
    p->idle_flag = 1U;

    if ((p->wr_total - p->rd_total) > UART_RX_BUF_SIZE)
    {
        p->overflow++;
        p->rd_total = p->wr_total - UART_RX_BUF_SIZE;
    }
    if ((p->wr_total - p->echo_total) > UART_RX_BUF_SIZE)
    {
        p->echo_total = p->wr_total - UART_RX_BUF_SIZE;
    }
}

#if defined(__CC_ARM)
/* ARMCC5 的 printf 重定向入口：printf 最终把每个字符交给 fputc，这里发到调试串口。 */
int fputc(int ch, FILE *stream)
{
    uint8_t c = (uint8_t)ch;

    (void)stream;
    Uart_Write(UART_Debug, &c, 1U);
    return (int)c;
}
#else
/* 若以后用 GCC 编译，保留 newlib 的 _write 入口（当前 Keil 不编译这一分支）。 */
int _write(int file, char *ptr, int len)
{
    (void)file;
    Uart_Write(UART_Debug, (const uint8_t *)ptr, (uint16_t)len);
    return len;
}
#endif
