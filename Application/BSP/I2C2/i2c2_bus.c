/**
  * @file    i2c2_bus.c
  * @brief   PB10/PB11 软件 I2C（开漏输出 + 外部上拉），服务 RX8010SJ RTC 等慢速器件
  *
  * 为什么用软件 I2C：
  *   - 板载 I2C2 的这两根脚原本就是普通 GPIO，不需要开硬件 I2C2 外设和 DMA；
  *   - 时钟速率由 i2c_delay() 决定（当前约 100kHz），现场换上拉电阻也容易调慢；
  *   - 一次只操作一个 I2C 事务，本工程只有主循环里的 RTC 会调用，不需要中断。
  *
  * 协议要点（7 位地址）：
  *   起始：SCL 为高时 SDA 由高变低；停止：SCL 为高时 SDA 由低变高；
  *   每个字节 MSB 先发，8 位之后第 9 个时钟看从机 ACK（低电平=应答）；
  *   读数据时最后一个字节由主机发 NACK，其余字节发 ACK。
  *
  * 引脚：SCL = PB10，SDA = PB11（在 board_config.h 中定义，Board_InitPins 已配成开漏）。
  */
#include "i2c2_bus.h"
#include "board_config.h"
#include "board.h"

#define I2C_SCL_PORT  GPIOB
#define I2C_SCL_PIN   GPIO_Pin_10
#define I2C_SDA_PORT  GPIOB
#define I2C_SDA_PIN   GPIO_Pin_11

/* 软件翻转 SCL/SDA 的四个宏；GPIO_SetBits 是“释放总线”，由外部上拉拉高。 */
#define SCL_H()  GPIO_SetBits(I2C_SCL_PORT, I2C_SCL_PIN)
#define SCL_L()  GPIO_ResetBits(I2C_SCL_PORT, I2C_SCL_PIN)
#define SDA_H()  GPIO_SetBits(I2C_SDA_PORT, I2C_SDA_PIN)
#define SDA_L()  GPIO_ResetBits(I2C_SDA_PORT, I2C_SDA_PIN)
#define SDA_IN() Bsp_GPIO_Read(I2C_SDA_PORT, I2C_SDA_PIN)   /* 读 SDA 实际电平 */

/**
  * 函    数：I2C 位间隔延时（约 5us 高/低各一次，总线约 100kHz）
  * 参    数：无
  * 返 回 值：无
  */
static void i2c_delay(void)
{
    Delay_Us(5);
}

/**
  * 函    数：初始化 PB10/PB11 为开漏输出并释放总线
  * 参    数：无
  * 返 回 值：无
  * 注    意：开漏模式下写 1 不会输出高，靠板上上拉电阻拉高；模式已由 Board_InitPins 配过，
  *           这里再次配置是为了 I2C2_Init 单独调用时也能工作。
  */
void I2C2_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOB, ENABLE);

    gpio.GPIO_Pin = I2C_SCL_PIN | I2C_SDA_PIN;
    gpio.GPIO_Mode = GPIO_Mode_Out_OD;      /* 开漏，高电平靠外部上拉 */
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &gpio);

    SCL_H();                               /* 释放 SCL/SDA，总线空闲为高 */
    SDA_H();
    i2c_delay();
}

/**
  * 函    数：产生 I2C 起始信号（SCL 高期间 SDA 下降沿）
  * 参    数：无
  * 返 回 值：无
  */
static void i2c_start(void)
{
    SDA_H();                               /* 先确保 SDA 高 */
    SCL_H();                               /* 释放 SCL 为高 */
    i2c_delay();
    SDA_L();                               /* SCL 高时 SDA 下降 = START */
    i2c_delay();
    SCL_L();                               /* 拉低 SCL，开始传数据 */
}

/**
  * 函    数：产生 I2C 停止信号（SCL 高期间 SDA 上升沿）
  * 参    数：无
  * 返 回 值：无
  */
static void i2c_stop(void)
{
    SDA_L();                               /* 先确保 SDA 低 */
    i2c_delay();
    SCL_H();                               /* 释放 SCL 为高 */
    i2c_delay();
    SDA_H();                               /* SCL 高时 SDA 上升 = STOP */
    i2c_delay();
}

/**
  * 函    数：发送 1 个数据位（在 SCL 高电平期间保持 SDA 稳定）
  * 参    数：bit 1=释放 SDA 为高，0=拉低 SDA
  * 返 回 值：无
  */
static void i2c_write_bit(uint8_t bit)
{
    if (bit)
    {
        SDA_H();
    }
    else
    {
        SDA_L();
    }
    i2c_delay();
    SCL_H();                               /* 上升沿后 SCL 高，从机采样 */
    i2c_delay();
    SCL_L();
}

/**
  * 函    数：读取 1 个数据位
  * 参    数：无
  * 返 回 值：读到的位（0/1）
  * 注    意：读之前先释放 SDA（SDA_H），否则主机拉低会读成 0。
  */
static uint8_t i2c_read_bit(void)
{
    uint8_t bit;

    SDA_H();                               /* 释放 SDA，由上拉决定 */
    i2c_delay();
    SCL_H();
    i2c_delay();
    bit = (SDA_IN() != 0U) ? 1u : 0u;      /* SCL 高时读 SDA */
    SCL_L();
    i2c_delay();

    return bit;
}

/**
  * 函    数：发送一个字节，MSB 先发
  * 参    数：byte 要发送的 8 位数据
  * 返 回 值：无
  * 注    意：不处理 ACK，调用方在调用后用 i2c_wait_ack() 检查从机应答。
  */
static void i2c_write_byte(uint8_t byte)
{
    for (uint8_t i = 0; i < 8; i++)
    {
        i2c_write_bit((byte & 0x80u) ? 1u : 0u);
        byte <<= 1;
    }
}

/**
  * 函    数：读取一个字节并发送 ACK/NACK
  * 参    数：ack 1=收到本字节后发 ACK（还要继续读），0=发 NACK（最后一个字节）
  * 返 回 值：读到的字节
  */
static uint8_t i2c_read_byte(uint8_t ack)
{
    uint8_t byte = 0;

    for (uint8_t i = 0; i < 8; i++)
    {
        byte = (uint8_t)((byte << 1) | i2c_read_bit());
    }
    i2c_write_bit(ack ? 0u : 1u); /* 0=ACK，1=NACK；ACK 是主机主动拉低 SDA */

    return byte;
}

/**
  * 函    数：第 9 个时钟读取从机应答
  * 参    数：无
  * 返 回 值：0 = 从机 ACK（SDA 低），1 = NACK 或没有从机（SDA 高）
  */
static uint8_t i2c_wait_ack(void)
{
    uint8_t nack;

    SDA_H();                               /* 主机释放 SDA，交给从机拉低 */
    i2c_delay();
    SCL_H();                               /* 第 9 个时钟 */
    i2c_delay();
    nack = (SDA_IN() != 0U) ? 1u : 0u;      /* 读到高 = NACK */
    SCL_L();
    i2c_delay();

    return nack;
}

/**
  * 函    数：探测某个 7 位 I2C 地址上是否有从机
  * 参    数：addr7 7 位从机地址（不含读写位）
  * 返 回 值：0 = 收到 ACK，-1 = 无应答
  */
int I2C2_Probe(uint8_t addr7)
{
    i2c_start();
    i2c_write_byte((uint8_t)(addr7 << 1));  /* 写方向，最低位 = 0 */
    int nack = i2c_wait_ack();
    i2c_stop();

    return nack ? -1 : 0;
}

/**
  * 函    数：从指定器件的寄存器地址连续读若干个字节
  * 参    数：addr7 7 位从机地址；reg 器件内部寄存器地址；
  *           buf 返回缓冲；len 要读的字节数
  * 返 回 值：0 成功，-1 参数错误或从机 NACK（已发停止信号）
  * 注    意：先写寄存器地址，再发重复起始信号切换到读方向；
  *           中间任何一次 NACK 都会释放总线并返回 -1。
  */
int I2C2_ReadReg(uint8_t addr7, uint8_t reg, uint8_t *buf, uint16_t len)
{
    if (buf == 0 || len == 0)
    {
        return -1;
    }

    i2c_start();
    i2c_write_byte((uint8_t)(addr7 << 1));  /* 写地址 + W */
    if (i2c_wait_ack())
    {
        i2c_stop();
        return -1;
    }
    i2c_write_byte(reg);                    /* 要读的寄存器编号 */
    if (i2c_wait_ack())
    {
        i2c_stop();
        return -1;
    }

    i2c_start(); /* repeated start：不释放总线，直接发起始+读方向 */
    i2c_write_byte((uint8_t)((addr7 << 1) | 1u));
    if (i2c_wait_ack())
    {
        i2c_stop();
        return -1;
    }

    for (uint16_t i = 0; i < len; i++)
    {
        /* 只有最后一个字节发 NACK，其余发 ACK。 */
        buf[i] = i2c_read_byte((i + 1u) < len);
    }
    i2c_stop();

    return 0;
}

/**
  * 函    数：向指定器件的寄存器地址连续写若干个字节
  * 参    数：addr7 7 位从机地址；reg 起始寄存器地址；
  *           buf 要写的数据；len 字节数
  * 返 回 值：0 成功，-1 参数错误或从机 NACK
  */
int I2C2_WriteReg(uint8_t addr7, uint8_t reg, const uint8_t *buf, uint16_t len)
{
    if (buf == 0 || len == 0)
    {
        return -1;
    }

    i2c_start();
    i2c_write_byte((uint8_t)(addr7 << 1));  /* 写地址 + W */
    if (i2c_wait_ack())
    {
        i2c_stop();
        return -1;
    }
    i2c_write_byte(reg);                    /* 起始寄存器地址，之后地址自动递增 */
    if (i2c_wait_ack())
    {
        i2c_stop();
        return -1;
    }
    for (uint16_t i = 0; i < len; i++)
    {
        i2c_write_byte(buf[i]);
        if (i2c_wait_ack())
        {
            i2c_stop();
            return -1;
        }
    }
    i2c_stop();

    return 0;
}

/**
  * 函    数：扫描 0x08~0x77 范围内所有有应答的 7 位地址
  * 参    数：found 输出地址数组；max 数组最多写几个（n 仍然统计实际总数）
  * 返 回 值：总线上有应答的器件个数（可能大于 max）
  * 注    意：启动日志只打印 found 里存下的前 max 个地址。
  */
uint8_t I2C2_Scan(uint8_t *found, uint8_t max)
{
    uint8_t n = 0;

    for (uint8_t addr = 0x08; addr <= 0x77; addr++)
    {
        if (I2C2_Probe(addr) == 0)
        {
            if (found != 0 && n < max)
            {
                found[n] = addr;
            }
            n++;
        }
    }

    return n;
}
