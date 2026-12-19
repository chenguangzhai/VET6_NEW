/**
  * @file    w25q16.c
  * @brief   W25Q16JV 2MB SPI Flash 驱动（软件 SPI：PB12=CS、PB13=CLK、PB14=DO/MISO、PB15=DI/MOSI）
  *
  * 为什么用软件 SPI：这 4 根脚占用的是普通 GPIO，不和 W5500/LCD 的硬件 SPI 复用冲突，
  * 也不需要额外开 SPI 外设和 DMA。单次位翻转约 1us，实际速率约 1MHz，足够存参数。
  * 读写注意事项：
  *   - Flash 写入前必须写使能 0x06；页编程只能在同一 256 字节页内，跨页由调用者拆；
  *   - 擦除最小单位是 4KB 扇区（0x20），擦除后数据为 0xFF；
  *   - 页编程/扇区擦除/整片擦除后都要轮询状态寄存器 1 的 BUSY 位；
  *   - BUSY 轮询内部会喂 TPL5010 看门狗，避免整片擦除 30s 时被复位。
  */
#include "w25q16.h"
#include "board_config.h"
#include "board.h"

/* 按 2026 VET6 原理图 p8：U23 的 2 脚 DO/IO1 接 PB14、5 脚 DI/IO0 接 PB15；
   原理图网络名 FLASH_MOSI/FLASH_MISO 是按芯片端命名的（与 MCU 方向相反）。
   所以 MCU 端：PB15=MOSI(去 Flash DI)、PB14=MISO(从 Flash DO 读)、PB12=CS、PB13=CLK。 */
#define W25_CS_PORT    GPIOB
#define W25_CS_PIN     GPIO_Pin_12
#define W25_CLK_PORT   GPIOB
#define W25_CLK_PIN    GPIO_Pin_13
#define W25_MOSI_PORT  GPIOB
#define W25_MOSI_PIN   GPIO_Pin_15
#define W25_MISO_PORT  GPIOB
#define W25_MISO_PIN   GPIO_Pin_14

#define W25_CS_LOW()   GPIO_ResetBits(W25_CS_PORT,   W25_CS_PIN)
#define W25_CS_HIGH()  GPIO_SetBits(W25_CS_PORT,     W25_CS_PIN)
#define W25_CLK_LOW()  GPIO_ResetBits(W25_CLK_PORT,  W25_CLK_PIN)
#define W25_CLK_HIGH() GPIO_SetBits(W25_CLK_PORT,    W25_CLK_PIN)
#define W25_MOSI(v)    Bsp_GPIO_Write(W25_MOSI_PORT, W25_MOSI_PIN, (v) != 0U)
#define W25_MISO()     Bsp_GPIO_Read(W25_MISO_PORT,  W25_MISO_PIN)

/* W25Q16 命令字（数据手册）。 */
#define W25_CMD_WRITE_ENABLE 0x06u   /* 写使能，页编程/擦除前必须发 */
#define W25_CMD_READ_STATUS1 0x05u   /* 读状态寄存器 1，bit0=BUSY */
#define W25_CMD_READ_DATA    0x03u   /* 连续读数据 */
#define W25_CMD_PAGE_PROGRAM 0x02u   /* 页编程，最多 256 字节 */
#define W25_CMD_SECTOR_ERASE 0x20u   /* 擦除 4KB 扇区 */
#define W25_CMD_CHIP_ERASE   0xC7u   /* 整片擦除（约 5~10s） */
#define W25_CMD_JEDEC_ID     0x9Fu   /* 读 JEDEC ID：W25Q16 = EF 40 15 */

static uint32_t s_jedec;    /* 最近一次读到的 JEDEC ID */

/**
  * 函    数：软件 SPI 收发一个字节（mode 0，MSB 先出）
  * 参    数：out 要发送的字节；同时由 MISO 采样 8 位作为返回值
  * 返 回 值：从 MISO 读到的字节
  * 注    意：上升沿后读 MISO；时钟高/低各延时 1us，速率约 500kHz~1MHz。
  */
static uint8_t spi_xfer(uint8_t out)
{
    uint8_t in = 0;
    for (uint8_t i = 0; i < 8; i++)
    {
        W25_MOSI(out & 0x80u);
        out <<= 1;
        W25_CLK_HIGH();
        Delay_Us(1);
        in = (uint8_t)((in << 1) | (W25_MISO() != 0U ? 1u : 0u));
        W25_CLK_LOW();
        Delay_Us(1);
    }
    return in;
}

/**
  * 函    数：拉低 CS 并发送一条 Flash 命令字
  * 参    数：cmd 命令字节
  * 返 回 值：无
  * 注    意：函数返回时 CS 仍为低，后续地址/数据字节由调用者继续发，最后必须拉高 CS。
  */
static void send_cmd(uint8_t cmd)
{
    W25_CS_LOW();
    (void)spi_xfer(cmd);
}

/**
  * 函    数：发送 24 位地址（高字节先发）
  * 参    数：addr 24 位字节地址
  * 返 回 值：无
  */
static void send_addr(uint32_t addr)
{
    (void)spi_xfer((uint8_t)(addr >> 16));
    (void)spi_xfer((uint8_t)(addr >> 8));
    (void)spi_xfer((uint8_t)addr);
}

/**
  * 函    数：等 W25Q16 内部操作结束（读状态寄存器 1 的 BUSY 位，轮询）
  * 参    数：timeout_ms 超时，毫秒（页编程典型 0.7~3ms，扇区擦除典型 45~400ms）
  * 返 回 值：0 = 已空闲；-1 = 超时（芯片不在/坏片/上电未稳）
  * 注    意：原实现是裸 while(BUSY)，片子在总线上但不应答时主循环永久卡死，
  *           TPL5010 也会因为一圈超 1s 而复位；这里加超时并把错误返回给调用者。
  */
static int wait_busy(uint32_t timeout_ms)
{
    uint32_t t0 = Board_Millis();

    W25_CS_LOW();
    (void)spi_xfer(W25_CMD_READ_STATUS1);
    while (spi_xfer(0xFFu) & 0x01u)
    {
        /* 整片擦除最长可达 30s，远超 1s 看门狗：忙等期间必须喂狗，
           否则 CLI `flash erase` 一定被 TPL5010 复位。 */
        Board_Watchdog_Feed();
        if ((Board_Millis() - t0) >= timeout_ms)
        {
            W25_CS_HIGH();
            return -1;
        }
    }
    W25_CS_HIGH();
    return 0;
}

/**
  * 函    数：初始化 W25Q16 的 GPIO 并读取 JEDEC ID 确认芯片
  * 参    数：无
  * 返 回 值：0 = ID 正确（EF4015，2MB）；-1 = 未找到/ID 不符
  * 注    意：即使没焊片也只在初始化时返回 -1，不阻塞、不再反复探测。
  */
int W25Q16_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB, ENABLE);

    /* CS/CLK/MOSI 推挽输出，MISO 上拉输入。 */
    GPIO_SetBits(W25_CS_PORT, W25_CS_PIN);
    GPIO_ResetBits(W25_CLK_PORT, W25_CLK_PIN);

    gpio.GPIO_Pin = W25_CS_PIN | W25_CLK_PIN | W25_MOSI_PIN;
    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &gpio);

    gpio.GPIO_Pin = W25_MISO_PIN;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOB, &gpio);

    W25_CS_HIGH();
    Delay_Us(10);

    s_jedec = W25Q16_JedecId();
    return (s_jedec == 0xEF4015u) ? 0 : -1;
}

/**
  * 函    数：读取 Flash 的 JEDEC ID（厂商 + 容量）
  * 参    数：无
  * 返 回 值：24 位 ID，正常 W25Q16 为 0xEF4015
  */
uint32_t W25Q16_JedecId(void)
{
    uint32_t id;

    send_cmd(W25_CMD_JEDEC_ID);
    id  = (uint32_t)spi_xfer(0xFFu) << 16;
    id |= (uint32_t)spi_xfer(0xFFu) << 8;
    id |= (uint32_t)spi_xfer(0xFFu);
    W25_CS_HIGH();

    return id;
}

/**
  * 函    数：从指定地址连续读数据
  * 参    数：addr 起始字节地址；buf 输出缓冲；len 字节数
  * 返 回 值：0 成功；-1 参数非法
  * 注    意：只发 0x03 命令 + 24 位地址后时钟输出 0xFF 读出数据，读期间 CS 保持低。
  */
int W25Q16_Read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    if (buf == 0 || len == 0)
    {
        return -1;
    }

    send_cmd(W25_CMD_READ_DATA);
    send_addr(addr);
    for (uint32_t i = 0; i < len; i++)
    {
        buf[i] = spi_xfer(0xFFu);
    }
    W25_CS_HIGH();

    return 0;
}

/**
  * 函    数：向一个 Flash 页内写数据（不跨页）
  * 参    数：addr 目标地址；buf 数据；len 字节数
  * 返 回 值：0 成功；-1 参数错误/跨页/超时
  * 注    意：要求 addr 低 8 位 + len <= 256，调用者负责按页拆分；
  *           内部发 0x06 写使能 -> 0x02 页编程 -> 等 BUSY 结束（2s 超时）。
  */
int W25Q16_WritePage(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    if (buf == 0 || len == 0 || len > 256)
    {
        return -1;
    }
    /* 不允许跨页：调用者必须按页拆。 */
    if (((addr & 0xFFu) + len) > 256u)
    {
        return -1;
    }

    send_cmd(W25_CMD_WRITE_ENABLE);
    W25_CS_HIGH();

    send_cmd(W25_CMD_PAGE_PROGRAM);
    send_addr(addr);
    for (uint32_t i = 0; i < len; i++)
    {
        (void)spi_xfer(buf[i]);
    }
    W25_CS_HIGH();
    return wait_busy(2000U);
}

/**
  * 函    数：擦除 addr 所在的 4KB 扇区
  * 参    数：addr 任意位于该扇区内的地址（内部按 4KB 对齐）
  * 返 回 值：0 成功；-1 擦除超时（2s）
  */
int W25Q16_EraseSector(uint32_t addr)
{
    send_cmd(W25_CMD_WRITE_ENABLE);
    W25_CS_HIGH();

    send_cmd(W25_CMD_SECTOR_ERASE);
    send_addr(addr & ~0xFFFu);
    W25_CS_HIGH();
    return wait_busy(2000U);       /* 擦除典型 45~400ms，2s 足够 */
}

/**
  * 函    数：擦除整片 Flash（约 5~10s，最长等 30s）
  * 参    数：无
  * 返 回 值：0 成功；-1 超时
  * 注    意：耗时远超看门狗周期，当前只留给关闭/维护看门狗的场景，CLI 不直接暴露。
  */
int W25Q16_EraseChip(void)
{
    send_cmd(W25_CMD_WRITE_ENABLE);
    W25_CS_HIGH();

    send_cmd(W25_CMD_CHIP_ERASE);
    W25_CS_HIGH();
    /* 整片擦除典型 5~10s，必然超过 TPL5010 的 1s 周期：只留给"看门狗关掉"的
       维护场景，CLI 刻意不暴露这条命令。超时给 30s，避免坏片永久卡死。 */
    return wait_busy(30000U);
}
