/**
  * @file    rx8010.c
  * @brief   RX8010SJ 实时时钟驱动（软件 I2C2：PB10=SCL、PB11=SDA，7 位地址 0x32）
  *
  * 寄存器沿用官方 15-RX8010SJ_RTC读写实验：
  *   0x10~0x16 = 秒/分/时/周/日/月/年，均为 BCD 编码；0x1F = 控制寄存器。
  * 读时间：一次连续读 7 个寄存器；周寄存器 0x13 是 one-hot 位图（bit0=周日）。
  * 写时间：先写 CTRL=0x40（停止内部计时）-> 写 7 个时间寄存器 -> CTRL=0x00 恢复计时。
  * 返回值约定：所有函数返回 0 表示成功/找到器件，返回 1 表示 I2C 失败/参数为空。
  */
#include "rx8010.h"
#include "i2c2_bus.h"

#define RX8010_ADDR7       0x32u
#define RX8010_REG_SEC     0x10u
#define RX8010_REG_CTRL    0x1Fu

/**
  * 函    数：BCD 码转普通二进制数（例如 0x25 -> 25）
  * 参    数：v BCD 字节
  * 返 回 值：0~99 的十进制数值
  */
static uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)(((v >> 4) * 10u) + (v & 0x0Fu));
}

/**
  * 函    数：普通二进制数转 BCD 码（例如 25 -> 0x25）
  * 参    数：v 0~99 的数值
  * 返 回 值：压缩 BCD 字节
  */
static uint8_t bin2bcd(uint8_t v)
{
    return (uint8_t)(((v / 10u) << 4) | (v % 10u));
}

/**
  * 函    数：由公历日期计算星期（与官方 RTC_Cal_Week 公式相同）
  * 参    数：year 完整年份（如 2026），month 1~12，day 1~31
  * 返 回 值：0=周日、1=周一 ... 6=周六
  */
static uint8_t calc_weekday(uint16_t year, uint8_t month, uint8_t day)
{
    uint8_t weekday;

    if (month == 1u || month == 2u)
    {
        month = (uint8_t)(month + 12u);
        year--;
    }
    weekday = (uint8_t)((day + 2u * month + 3u * (month + 1u) / 5u +
                         year + year / 4u - year / 100u + year / 400u) % 7u + 1u);
    if (weekday == 7u)
    {
        weekday = 0u;
    }
    return weekday;
}

/**
  * 函    数：探测 RX8010SJ 是否在 I2C2 上应答
  * 参    数：无
  * 返 回 值：0 = 找到器件，1 = 无应答
  * 注    意：只做地址探测，不清时间、不启动振荡器配置；I2C2_Init 要先调用。
  */
uint8_t RX8010_Init(void)
{
    return (I2C2_Probe(RX8010_ADDR7) == 0) ? 0u : 1u;
}

/**
  * 函    数：连续读取 RX8010SJ 的秒/分/时/周/日/月/年并转换为普通数值
  * 参    数：t 输出时间结构体（指针不能为 NULL）
  * 返 回 值：0 成功，1 参数非法或 I2C 失败
  * 注    意：秒/分/时/日/月寄存器高位可能是标志位，因此分别做掩码 0x7F/0x3F/0x1F；
  *           星期字节是 one-hot，需要按位循环转换，不能直接当数字用。
  */
uint8_t RX8010_Read(RX8010_Time *t)
{
    uint8_t b[7];

    if (t == 0)
    {
        return 1u;
    }
    if (I2C2_ReadReg(RX8010_ADDR7, RX8010_REG_SEC, b, sizeof(b)) != 0)
    {
        return 1u;
    }

    t->second  = bcd2bin(b[0] & 0x7Fu);
    t->minute  = bcd2bin(b[1] & 0x7Fu);
    t->hour    = bcd2bin(b[2] & 0x3Fu);
    /* 0x13 是 one-hot 位图：bit0=周日 … bit6=周六（例程 RX8010SJ.c:258-270 逐位扫）。
       以前写成 b[3]&0x07 当二进制数，周三之后全错。 */
    t->weekday = 0xFFu;
    {
        uint8_t i;
        for (i = 0u; i < 7u; i++)
        {
            if ((b[3] & (uint8_t)(1u << i)) != 0u)
            {
                t->weekday = i;
                break;
            }
        }
    }
    t->day     = bcd2bin(b[4] & 0x3Fu);
    t->month   = bcd2bin(b[5] & 0x1Fu);
    t->year    = bcd2bin(b[6]);
    return 0u;
}

/**
  * 函    数：写入时间到 RX8010SJ（自动计算星期）
  * 参    数：t 要写入的时间结构体（year 为 0~99，表示 2000~2099）
  * 返 回 值：0 成功，1 参数非法或任一步 I2C 写失败
  * 注    意：写寄存器前 CTRL=0x40 停止计时，写完必须恢复 CTRL=0x00；
  *           中途失败直接返回 1，不保证计时器已恢复（需要调用方重新初始化/重试）。
  */
uint8_t RX8010_Write(const RX8010_Time *t)
{
    uint8_t b[7];
    uint8_t ctrl = 0x40u;

    if (t == 0)
    {
        return 1u;
    }

    b[0] = bin2bcd(t->second) & 0x7Fu;
    b[1] = bin2bcd(t->minute) & 0x7Fu;
    b[2] = bin2bcd(t->hour) & 0x3Fu;
    b[3] = (uint8_t)(1u << calc_weekday((uint16_t)(2000u + t->year), t->month, t->day));
    b[4] = bin2bcd(t->day) & 0x3Fu;
    b[5] = bin2bcd(t->month) & 0x1Fu;
    b[6] = bin2bcd(t->year);

    if (I2C2_WriteReg(RX8010_ADDR7, RX8010_REG_CTRL, &ctrl, 1) != 0)
    {
        return 1u;
    }
    if (I2C2_WriteReg(RX8010_ADDR7, RX8010_REG_SEC, b, sizeof(b)) != 0)
    {
        return 1u;
    }
    ctrl = 0x00u;
    return (I2C2_WriteReg(RX8010_ADDR7, RX8010_REG_CTRL, &ctrl, 1) == 0) ? 0u : 1u;
}
