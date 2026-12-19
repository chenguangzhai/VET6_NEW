/**
  * @file    lcd_ili9341.c
  * @brief   2.4 寸 ILI9341 LCD 驱动（软件 SPI，引脚见 board_config.h）
  *
  * 引脚分工：
  *   PC6 = RES 复位，PC7 = MOSI，PC8 = CLK；
  *   PD12 = CS1 片选，PD15 = DC（0=命令，1=数据），PD14 = BLK 背光；
  *   PD10 = PEN（触摸中断，本文件只配成输入），PD13 = MISO（未用于刷屏）。
  *   LCD 与电阻触摸共用 CLK/MOSI/DC 等线，CS1=PD12 归 LCD，CS2=PD11 归触摸。
  *
 * 通信协议：仅写不进读的 SPI mode 0，每个字节 MSB 先发；SCK 上升沿 LCD 采样。
 * 初始化序列和寄存器值沿用官方实验例程（240x320 / 320x240 由 USE_HORIZONTAL 定，RGB565）。
 *
 * 文字显示：LCD_ShowChar / LCD_ShowString / LCD_ShowIntNum / LCD_ShowFloatNum /
 * LCD_Printf 从参考工程 LCD_Hardware_SPI/LCD.c 移植，字库来自参考工程的
 * LCD_Data.c；底层写像素改成当前驱动的 lcd_set_window + lcd_spi_byte。
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lcd_ili9341.h"
#include "LCD_Data.h"
#include "board_config.h"
#include "board.h"

#define LCD_RES_PORT   GPIOC
#define LCD_RES_PIN    GPIO_Pin_6
#define LCD_MOSI_PORT  GPIOC
#define LCD_MOSI_PIN   GPIO_Pin_7
#define LCD_CLK_PORT   GPIOC
#define LCD_CLK_PIN    GPIO_Pin_8

#define LCD_CS1_PORT   GPIOD
#define LCD_CS1_PIN    GPIO_Pin_12
#define LCD_DC_PORT    GPIOD
#define LCD_DC_PIN     GPIO_Pin_15
#define LCD_BLK_PORT   GPIOD
#define LCD_BLK_PIN    GPIO_Pin_14
#define LCD_PEN_PORT   GPIOD
#define LCD_PEN_PIN    GPIO_Pin_10
#define LCD_MISO_PORT  GPIOD
#define LCD_MISO_PIN   GPIO_Pin_13

#define LCD_CS_LOW()   GPIO_ResetBits(LCD_CS1_PORT, LCD_CS1_PIN)
#define LCD_CS_HIGH()  GPIO_SetBits(LCD_CS1_PORT, LCD_CS1_PIN)
#define LCD_DC_CMD()   GPIO_ResetBits(LCD_DC_PORT, LCD_DC_PIN)
#define LCD_DC_DATA()  GPIO_SetBits(LCD_DC_PORT, LCD_DC_PIN)
#define LCD_CLK_LOW()  GPIO_ResetBits(LCD_CLK_PORT, LCD_CLK_PIN)
#define LCD_CLK_HIGH() GPIO_SetBits(LCD_CLK_PORT, LCD_CLK_PIN)
#define LCD_MOSI(v)    Bsp_GPIO_Write(LCD_MOSI_PORT, LCD_MOSI_PIN, (v) != 0U)

/**
  * 函    数：软件 SPI 发送一个字节给 LCD
  * 参    数：value 要发送的字节（MSB 先出）
  * 返 回 值：无
  * 注    意：只写不读；调用前必须由上层设置 DC=命令/数据并选中 CS。
  */
static void lcd_spi_byte(uint8_t value)
{
    for (uint8_t i = 0; i < 8; i++)
    {
        LCD_MOSI(value & 0x80u);
        value <<= 1;
        LCD_CLK_HIGH();
        LCD_CLK_LOW();
    }
}

/**
  * 函    数：发送一条 LCD 命令（DC=0）
  * 参    数：cmd ILI9341 命令字
  * 返 回 值：无
  */
static void lcd_cmd(uint8_t cmd)
{
    LCD_DC_CMD();
    lcd_spi_byte(cmd);
}

/**
  * 函    数：发送一个 LCD 数据字节（DC=1）
  * 参    数：data 命令参数或像素字节
  * 返 回 值：无
  */
static void lcd_data(uint8_t data)
{
    LCD_DC_DATA();
    lcd_spi_byte(data);
}

/**
  * 函    数：发送“命令 + 若干参数数据”
  * 参    数：cmd 命令字；data 参数数组；len 参数字节数
  * 返 回 值：无
  */
static void lcd_cmd_data(uint8_t cmd, const uint8_t *data, uint16_t len)
{
    lcd_cmd(cmd);
    for (uint16_t i = 0; i < len; i++)
    {
        lcd_data(data[i]);
    }
}

/**
  * 函    数：设置刷屏窗口（列地址 0x2A、行地址 0x2B）
  * 参    数：x0/y0/x1/y1 窗口左上/右下角的屏幕坐标（闭区间）
  * 返 回 值：无
  * 注    意：每项地址参数先高字节后低字节；设置后写 0x2C 即连续写入该窗口像素。
  */
static void lcd_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    uint8_t d[4];

    d[0] = (uint8_t)(x0 >> 8); d[1] = (uint8_t)x0;
    d[2] = (uint8_t)(x1 >> 8); d[3] = (uint8_t)x1;
    lcd_cmd_data(0x2Au, d, 4);

    d[0] = (uint8_t)(y0 >> 8); d[1] = (uint8_t)y0;
    d[2] = (uint8_t)(y1 >> 8); d[3] = (uint8_t)y1;
    lcd_cmd_data(0x2Bu, d, 4);
}

/**
  * 函    数：LCD 硬件复位并执行 ILI9341 官方初始化序列
  * 参    数：无
  * 返 回 值：无
  * 注    意：初始化里有约 440ms 的纯延时（复位 300ms + sleep out 120ms + 开显示 20ms）；
  *           主函数在之后会补喂一次 TPL5010，避免上电阶段被看门狗复位。
  *           引脚方向由本函数重新配置，因此可以不依赖 Board_InitPins 的顺序。
  */
void LCD_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC | RCC_APB2Periph_GPIOD, ENABLE);

    LCD_CS_HIGH();
    LCD_CLK_LOW();

    gpio.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_Pin = LCD_RES_PIN | LCD_MOSI_PIN | LCD_CLK_PIN;
    GPIO_Init(GPIOC, &gpio);
    gpio.GPIO_Pin = LCD_CS1_PIN | LCD_DC_PIN | LCD_BLK_PIN;
    GPIO_Init(GPIOD, &gpio);

    gpio.GPIO_Pin = LCD_PEN_PIN | LCD_MISO_PIN;
    gpio.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(GPIOD, &gpio);

    /* 与官方 13-LCD 例程一致的硬件复位时序 */
    GPIO_ResetBits(LCD_RES_PORT, LCD_RES_PIN);
    Delay_Ms(100);
    GPIO_SetBits(LCD_RES_PORT, LCD_RES_PIN);
    Delay_Ms(100);
    GPIO_SetBits(LCD_BLK_PORT, LCD_BLK_PIN);
    Delay_Ms(100);

    LCD_CS_LOW();

    lcd_cmd(0x11); /* sleep out */
    Delay_Ms(120);

    {
        /* 下面各数组全是官方初始化序列的寄存器参数：数组名对应命令寄存器。 */
        static const uint8_t cf[]  = {0x00, 0xC1, 0x30};
        static const uint8_t ed[]  = {0x64, 0x03, 0x12, 0x81};
        static const uint8_t e8[]  = {0x85, 0x00, 0x79};
        static const uint8_t cb[]  = {0x39, 0x2C, 0x00, 0x34, 0x02};
        static const uint8_t f7[]  = {0x20};
        static const uint8_t ea[]  = {0x00, 0x00};
        static const uint8_t c0[]  = {0x1D};
        static const uint8_t c1[]  = {0x12};
        static const uint8_t c5[]  = {0x33, 0x3F};
        static const uint8_t c7[]  = {0x92};
        /* 方向四档同官方 lcd_init.c：0=0x08、1=0xC8、2=0x78、3=0xA8（由 board_config.h 的
           USE_HORIZONTAL 选，对应 240x320 或 320x240，见 lcd_ili9341.h 的 LCD_W/LCD_H）。 */
#if (USE_HORIZONTAL == 0)
        static const uint8_t mad[] = {0x08};
#elif (USE_HORIZONTAL == 1)
        static const uint8_t mad[] = {0xC8};
#elif (USE_HORIZONTAL == 2)
        static const uint8_t mad[] = {0x78};
#else
        static const uint8_t mad[] = {0xA8};
#endif
        static const uint8_t pix[] = {0x55};
        static const uint8_t b1[]  = {0x00, 0x12};
        static const uint8_t b6[]  = {0x0A, 0xA2};
        static const uint8_t b44[] = {0x02};
        static const uint8_t f2[]  = {0x00};
        static const uint8_t g26[] = {0x01};
        static const uint8_t gp[]  = {
            0x0F, 0x22, 0x1C, 0x1B, 0x08, 0x0F, 0x48, 0xB8,
            0x34, 0x05, 0x0C, 0x09, 0x0F, 0x07, 0x00,
        };
        static const uint8_t gn[]  = {
            0x00, 0x23, 0x24, 0x07, 0x10, 0x07, 0x38, 0x47,
            0x4B, 0x0A, 0x13, 0x06, 0x30, 0x38, 0x0F,
        };

        lcd_cmd_data(0xCFu, cf, sizeof(cf));
        /* 逐条发送 ILI9341 命令；具体含义见官方数据手册和实验 13-LCD 例程。 */
        lcd_cmd_data(0xEDu, ed, sizeof(ed));
        lcd_cmd_data(0xE8u, e8, sizeof(e8));
        lcd_cmd_data(0xCBu, cb, sizeof(cb));
        lcd_cmd_data(0xF7u, f7, sizeof(f7));
        lcd_cmd_data(0xEAu, ea, sizeof(ea));
        lcd_cmd_data(0xC0u, c0, sizeof(c0));
        lcd_cmd_data(0xC1u, c1, sizeof(c1));
        lcd_cmd_data(0xC5u, c5, sizeof(c5));
        lcd_cmd_data(0xC7u, c7, sizeof(c7));
        lcd_cmd_data(0x3Au, pix, sizeof(pix));
        lcd_cmd_data(0x36u, mad, sizeof(mad));
        lcd_cmd_data(0xB1u, b1, sizeof(b1));
        lcd_cmd_data(0xB6u, b6, sizeof(b6));
        lcd_cmd_data(0x44u, b44, sizeof(b44));
        lcd_cmd_data(0xF2u, f2, sizeof(f2));
        lcd_cmd_data(0x26u, g26, sizeof(g26));
        lcd_cmd_data(0xE0u, gp, sizeof(gp));
        lcd_cmd_data(0xE1u, gn, sizeof(gn));
    }

    lcd_cmd(0x29); /* display on 开显示 */
    Delay_Ms(20);
    LCD_CS_HIGH();
}

/**
  * 函    数：在指定矩形区域填充一种 RGB565 颜色
  * 参    数：x/y 左上角坐标；w/h 宽高；color RGB565 颜色值（高字节先发）
  * 返 回 值：无
  * 注    意：坐标越界部分会被裁到屏幕范围内；w/h=0 或起点在屏外直接返回。
  *           CPU 用软件 SPI 逐像素写，整屏 240x320 很慢，主循环不要频繁调用整屏填充。
  */
void LCD_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    uint16_t x1 = (uint16_t)(x + w - 1u);
    uint16_t y1 = (uint16_t)(y + h - 1u);
    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)color;

    if (w == 0 || h == 0 || x >= LCD_W || y >= LCD_H)
    {
        return;
    }
    if (x1 >= LCD_W) x1 = LCD_W - 1u;
    if (y1 >= LCD_H) y1 = LCD_H - 1u;

    LCD_CS_LOW();
    lcd_set_window(x, y, x1, y1);       /* 2A/2B：限制写入范围 */
    lcd_cmd(0x2Cu);                     /* memory write：开始写显存 */
    LCD_DC_DATA();                      /* 后续都是像素数据 */

    /* RGB565 每个像素 2 字节：先高字节（R/G 高位），再低字节。 */
    for (uint32_t n = (uint32_t)(x1 - x + 1u) * (uint32_t)(y1 - y + 1u); n > 0; n--)
    {
        lcd_spi_byte(hi);
        lcd_spi_byte(lo);
    }
    LCD_CS_HIGH();
}

/**
  * 函    数：整屏填充一种颜色（常用于上电清屏）
  * 参    数：color RGB565 颜色值
  * 返 回 值：无
  */
void LCD_Fill(uint16_t color)
{
    LCD_FillRect(0, 0, LCD_W, LCD_H, color);
}

/**
  * 函    数：画一个像素点
  * 参    数：x/y 坐标；color RGB565 颜色
  * 返 回 值：无
  */
void LCD_DrawPixel(uint16_t x, uint16_t y, uint16_t color)
{
    LCD_FillRect(x, y, 1, 1, color);
}

/**
  * 函    数：按字号给出 ASCII 字模每行的字节数
  * 参    数：sizey 字号（LCD_6X12 / LCD_8X16 / LCD_12X24 / LCD_16X32）
  * 返 回 值：每行字节数；字号不支持时返回 0
  */
static uint8_t lcd_ascii_stride(uint8_t sizey)
{
    switch (sizey)
    {
        case LCD_6X12:
        case LCD_8X16:
            return 1U;
        case LCD_12X24:
        case LCD_16X32:
            return 2U;
        default:
            return 0U;
    }
}

/**
  * 函    数：按字号选出 ASCII 字模库
  * 参    数：sizey 字号
  * 返 回 值：字模库首地址；字号不支持时返回 NULL
  */
static const uint8_t *lcd_ascii_font(uint8_t sizey)
{
    switch (sizey)
    {
        case LCD_6X12:  return &LCD_F6X12[0][0];
        case LCD_8X16:  return &LCD_F8X16[0][0];
        case LCD_12X24: return &LCD_F12X24[0][0];
        case LCD_16X32: return &LCD_F16X32[0][0];
        default:        return NULL;
    }
}

/**
  * 函    数：在参考汉字字库里查找一个 UTF-8 字符的点阵
  * 参    数：sizey 字号；text 单个 UTF-8 字符（'\0' 结尾）；stride 输出每行字节数
  * 返 回 值：点阵首地址；字号不支持时返回 NULL
  * 注    意：字库末尾有一条 Index 为空的缺省字模（参考自带的问号框），
  *           查不到的字会停在该项并返回它；stride = 每行字节数 = ceil(sizey/8)。
  */
static const uint8_t *lcd_find_cn(uint8_t sizey, const char *text, uint8_t *stride)
{
    uint16_t i = 0U;
    const uint8_t *bits = NULL;

    switch (sizey)
    {
        case LCD_6X12:
            for (i = 0U; LCD_tfont12[i].Index[0] != '\0'; i++)
            {
                if (strcmp(LCD_tfont12[i].Index, text) == 0) break;
            }
            bits = (const uint8_t *)&LCD_tfont12[i].Data[0];
            break;
        case LCD_8X16:
            for (i = 0U; LCD_tfont16[i].Index[0] != '\0'; i++)
            {
                if (strcmp(LCD_tfont16[i].Index, text) == 0) break;
            }
            bits = (const uint8_t *)&LCD_tfont16[i].Data[0];
            break;
        case LCD_12X24:
            for (i = 0U; LCD_tfont24[i].Index[0] != '\0'; i++)
            {
                if (strcmp(LCD_tfont24[i].Index, text) == 0) break;
            }
            bits = (const uint8_t *)&LCD_tfont24[i].Msk[0];
            break;
        case LCD_16X32:
            for (i = 0U; LCD_tfont32[i].Index[0] != '\0'; i++)
            {
                if (strcmp(LCD_tfont32[i].Index, text) == 0) break;
            }
            bits = (const uint8_t *)&LCD_tfont32[i].Msk[0];
            break;
        default:
            break;
    }

    if (bits != NULL)
    {
        *stride = (uint8_t)((sizey + 7U) / 8U);
    }
    return bits;
}

/**
  * 函    数：按点阵数据绘制一个字形（ASCII 和汉字共用）
  * 参    数：x/y 左上角坐标；bits 点阵首地址（按行存放，每字节低位在左）
  *           sizex/sizey 字宽/字高（像素）；stride 点阵每行字节数
  *           fc 字色；bc 背景色；mode 0=覆盖背景，1=透明叠加
  * 返 回 值：无
  * 注    意：位序与参考工程一致（每字节低位先画）。超出屏幕的部分自动裁剪。
  *           mode=0 一次设好可见窗口连续写像素；mode=1 只画点阵为 1 的前景像素。
  */
static void lcd_show_glyph(uint16_t x, uint16_t y, const uint8_t *bits,
                           uint8_t sizex, uint8_t sizey, uint8_t stride,
                           uint16_t fc, uint16_t bc, uint8_t mode)
{
    uint16_t row;
    uint16_t col;
    uint16_t x_end;
    uint16_t y_end;

    if ((bits == NULL) || (x >= LCD_W) || (y >= LCD_H))
    {
        return;
    }

    /* 只画屏幕内的矩形，右下角坐标（闭区间）。 */
    x_end = ((uint32_t)x + (uint32_t)sizex > LCD_W) ? (uint16_t)(LCD_W - 1U)
                                                   : (uint16_t)(x + sizex - 1U);
    y_end = ((uint32_t)y + (uint32_t)sizey > LCD_H) ? (uint16_t)(LCD_H - 1U)
                                                   : (uint16_t)(y + sizey - 1U);

    if (mode != 0U)
    {
        /* 透明叠加：背景不擦，只把点阵里为 1 的像素画成前景色。 */
        for (row = y; row <= y_end; row++)
        {
            const uint8_t *line = bits + (uint32_t)(row - y) * (uint32_t)stride;
            for (col = x; col <= x_end; col++)
            {
                uint16_t dx = (uint16_t)(col - x);
                if ((line[dx >> 3] & (uint8_t)(1U << (dx & 7U))) != 0U)
                {
                    LCD_DrawPixel(col, row, fc);
                }
            }
        }
        return;
    }

    /* 覆盖背景：设好窗口后按行连续写 fc/bc 两字节 RGB565 像素。 */
    LCD_CS_LOW();
    lcd_set_window(x, y, x_end, y_end);
    lcd_cmd(0x2Cu);
    LCD_DC_DATA();
    for (row = y; row <= y_end; row++)
    {
        const uint8_t *line = bits + (uint32_t)(row - y) * (uint32_t)stride;
        for (col = x; col <= x_end; col++)
        {
            uint16_t dx = (uint16_t)(col - x);
            uint16_t color = ((line[dx >> 3] & (uint8_t)(1U << (dx & 7U))) != 0U) ? fc : bc;
            lcd_spi_byte((uint8_t)(color >> 8));
            lcd_spi_byte((uint8_t)color);
        }
    }
    LCD_CS_HIGH();
}

/**
  * 函    数：在指定位置显示一个 ASCII 字符
  * 参    数：x/y 左上角坐标；num 字符编码（0x20~0x7E 可见 ASCII）
  *           fc 字色；bc 背景色；sizey 字号（LCD_6X12 / LCD_8X16 / LCD_12X24 / LCD_16X32）
  *           mode 0=覆盖背景（用 bc 填满字模框），1=透明叠加（只画字）
  * 返 回 值：无
  * 注    意：字号不支持时不绘制；num 不在可见 ASCII 范围时按空格占位。
  */
void LCD_ShowChar(uint16_t x, uint16_t y, uint8_t num, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode)
{
    const uint8_t *base;
    uint8_t stride;
    uint8_t index;

    stride = lcd_ascii_stride(sizey);
    base = lcd_ascii_font(sizey);
    if ((stride == 0U) || (base == NULL))
    {
        return;
    }
    if ((num < 0x20U) || (num > 0x7EU))
    {
        num = 0x20U;
    }
    index = (uint8_t)(num - 0x20U); /* 参考 ASCII 字库从空格 0x20 开始，共 95 个 */
    lcd_show_glyph(x, y, base + (uint32_t)index * (uint32_t)stride * (uint32_t)sizey,
                   (uint8_t)(sizey / 2U), sizey, stride, fc, bc, mode);
}

/**
  * 函    数：在指定位置显示字符串（支持可见 ASCII 与字库内 UTF-8 中文混排）
  * 参    数：X/Y 左上角坐标；String 以 '\0' 结尾的字符串
  *           fc 字色；bc 背景色；sizey 字号；mode 0=覆盖背景，1=透明叠加
  * 返 回 值：无
  * 注    意：一个 ASCII 占 sizey/2 宽，一个多字节字符占 sizey 宽；
  *           字库外的字符显示参考字库自带的缺省图；不换行，超出屏幕右侧的不绘制。
  */
void LCD_ShowString(uint16_t X, uint16_t Y, const char *String, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode)
{
    const uint8_t *s = (const uint8_t *)String;
    const uint8_t *ascii;
    uint8_t ascii_stride;
    uint16_t i = 0U;
    uint32_t xoff = 0U;
    char single[5];

    if (String == NULL)
    {
        return;
    }
    ascii_stride = lcd_ascii_stride(sizey);
    ascii = lcd_ascii_font(sizey);
    if ((ascii_stride == 0U) || (ascii == NULL))
    {
        return;
    }

    while (s[i] != 0U) /* 逐字符遍历，直到字符串结束 */
    {
        uint8_t len;
        uint32_t dx;

        /* 按 UTF-8 首字节判断字符占 1~4 字节，完整拷进 single[] 后再显示。 */
        if ((s[i] & 0x80U) == 0x00U)
        {
            len = 1U;
            single[0] = (char)s[i++];
        }
        else if ((s[i] & 0xE0U) == 0xC0U)
        {
            len = 2U;
            single[0] = (char)s[i++];
            if (s[i] == 0U) break;
            single[1] = (char)s[i++];
        }
        else if ((s[i] & 0xF0U) == 0xE0U)
        {
            len = 3U;
            single[0] = (char)s[i++];
            if (s[i] == 0U) break;
            single[1] = (char)s[i++];
            if (s[i] == 0U) break;
            single[2] = (char)s[i++];
        }
        else if ((s[i] & 0xF8U) == 0xF0U)
        {
            len = 4U;
            single[0] = (char)s[i++];
            if (s[i] == 0U) break;
            single[1] = (char)s[i++];
            if (s[i] == 0U) break;
            single[2] = (char)s[i++];
            if (s[i] == 0U) break;
            single[3] = (char)s[i++];
        }
        else
        {
            i++; /* 非法 UTF-8 起始字节：跳过，继续找下一个字符 */
            continue;
        }
        single[len] = '\0';

        dx = (uint32_t)X + xoff;
        if (len == 1U)
        {
            /* ASCII 字符：从对应字号字库取模，左到右占 sizey/2 像素。 */
            uint8_t code = (uint8_t)single[0];
            if ((code < 0x20U) || (code > 0x7EU))
            {
                code = 0x20U;
            }
            if (dx < LCD_W)
            {
                lcd_show_glyph((uint16_t)dx, Y,
                               ascii + (uint32_t)(code - 0x20U) * (uint32_t)ascii_stride * (uint32_t)sizey,
                               (uint8_t)(sizey / 2U), sizey, ascii_stride, fc, bc, mode);
            }
            xoff += (uint32_t)(sizey / 2U);
        }
        else
        {
            /* 中文和全角符号：按字号查汉字字库，左到右占 sizey 像素。 */
            uint8_t cn_stride = 0U;
            const uint8_t *bits = lcd_find_cn(sizey, single, &cn_stride);
            if ((bits != NULL) && (dx < LCD_W))
            {
                lcd_show_glyph((uint16_t)dx, Y, bits, sizey, sizey, cn_stride, fc, bc, mode);
            }
            xoff += (uint32_t)sizey;
        }
    }
}

/**
  * 函    数：计算 10 的 n 次方（n <= 9）
  * 参    数：n 指数
  * 返 回 值：10^n，uint32_t 结果
  */
static uint32_t lcd_pow10(uint8_t n)
{
    uint32_t result = 1U;

    while (n > 0U)
    {
        result *= 10U;
        n--;
    }
    return result;
}

/**
  * 函    数：在指定位置显示一个无符号整数
  * 参    数：x/y 左上角坐标；num 要显示的整数（uint16_t）；len 显示宽度（字符数）
  *           fc 字色；bc 背景色；sizey 字号
  * 返 回 值：无
  * 注    意：高位补空格（例如 num=25,len=4 显示 "  25"）；固定覆盖背景模式。
  *           len 取 1~10；字号不支持或 len 越界时不绘制。
  */
void LCD_ShowIntNum(uint16_t x, uint16_t y, uint16_t num, uint8_t len, uint16_t fc, uint16_t bc, uint8_t sizey)
{
    uint8_t t;
    uint8_t temp;
    uint8_t enshow = 0U;
    uint8_t sizex;

    if ((len == 0U) || (len > 10U) || (lcd_ascii_stride(sizey) == 0U))
    {
        return;
    }
    sizex = (uint8_t)(sizey / 2U);
    for (t = 0U; t < len; t++)
    {
        uint32_t px = (uint32_t)x + (uint32_t)t * (uint32_t)sizex;
        temp = (uint8_t)((num / lcd_pow10((uint8_t)(len - t - 1U))) % 10U);
        if ((enshow == 0U) && (t < (uint8_t)(len - 1U)))
        {
            if (temp == 0U)
            {
                if (px < LCD_W)
                {
                    LCD_ShowChar((uint16_t)px, y, (uint8_t)' ', fc, bc, sizey, 0U);
                }
                continue;
            }
            enshow = 1U;
        }
        if (px < LCD_W)
        {
            LCD_ShowChar((uint16_t)px, y, (uint8_t)('0' + temp), fc, bc, sizey, 0U);
        }
    }
}

/**
  * 函    数：在指定位置显示一个保留两位小数的浮点数
  * 参    数：x/y 左上角坐标；num 要显示的浮点数；len 总位数（含 2 位小数，不含小数点）
  *           fc 字色；bc 背景色；sizey 字号
  * 返 回 值：无
  * 注    意：沿用参考实现 num1 = (uint16_t)(num*100)，最多 655.35、小数直接截断；
  *           固定覆盖背景模式。只建议用于临时显示，正式格式化请用 Board_FmtFixed1
  *           转成字符串后再走 LCD_Printf("%s")。
  */
void LCD_ShowFloatNum(uint16_t x, uint16_t y, float num, uint8_t len, uint16_t fc, uint16_t bc, uint8_t sizey)
{
    uint8_t t;
    uint8_t temp;
    uint8_t sizex;
    uint8_t n = len;
    uint16_t num1;

    if ((len == 0U) || (len > 10U) || (lcd_ascii_stride(sizey) == 0U))
    {
        return;
    }
    if ((num < 0.0f) || (num > 655.35f))
    {
        return;
    }
    sizex = (uint8_t)(sizey / 2U);
    num1 = (uint16_t)(num * 100.0f);
    for (t = 0U; t < n; t++)
    {
        uint32_t px;

        temp = (uint8_t)((num1 / lcd_pow10((uint8_t)(n - t - 1U))) % 10U);
        if (t == (uint8_t)(n - 2U)) /* 倒数第二位前插入小数点 */
        {
            px = (uint32_t)x + (uint32_t)(n - 2U) * (uint32_t)sizex;
            if (px < LCD_W)
            {
                LCD_ShowChar((uint16_t)px, y, (uint8_t)'.', fc, bc, sizey, 0U);
            }
            t++;
            n++;
        }
        px = (uint32_t)x + (uint32_t)t * (uint32_t)sizex;
        if (px < LCD_W)
        {
            LCD_ShowChar((uint16_t)px, y, (uint8_t)('0' + temp), fc, bc, sizey, 0U);
        }
    }
}

/**
  * 函    数：在指定位置按 printf 风格格式化并显示文字（ASCII 与字库内中文可混排）
  * 参    数：X/Y 文字左上角坐标（负数或完全在屏外时不绘制）
  *           fc 字色；bc 背景色；FontSize 字号；mode 0=覆盖背景，1=透明叠加
  *           format printf 风格格式串；... 与 format 对应的可变参数
  * 返 回 值：无
  * 注    意：内部用 char[256] + vsnprintf，超过 255 字节自动截断（不用无边界 vsprintf）；
  *           栈上占 256 字节，不要在中断里调用。链接的是 microlib，不要用 %f；
  *           浮点先用 Board_FmtFixed1() 转成字符串，再用 "%s" 显示。
  */
void LCD_Printf(int16_t X, int16_t Y, uint16_t fc, uint16_t bc, uint8_t FontSize, uint8_t mode, const char *format, ...)
{
    char text[256];
    va_list args;

    if ((format == NULL) || (X < 0) || (Y < 0))
    {
        return;
    }
    va_start(args, format);
    (void)vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    text[sizeof(text) - 1U] = '\0'; /* 双保险：确保缓冲末尾有结束符 */
    LCD_ShowString((uint16_t)X, (uint16_t)Y, text, fc, bc, FontSize, mode);
}
