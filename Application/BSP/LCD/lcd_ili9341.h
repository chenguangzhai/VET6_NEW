/**
 * @file    lcd_ili9341.h
 * @brief   VET6 2.4 寸 8P SPI LCD（ILI9341 类，软件 SPI）
 *
 * 脚位：RES=PC6、MOSI=PC7、CLK=PC8、CS1=PD12、DC=PD15、
 *       BLK=PD14、PEN=PD10（触摸中断）、MISO=PD13。
 * CS2=PD11 归触摸驱动所有，本驱动不再拉它。
 * 原理图只写“2.4 寸 8P + 触摸”，未写控制器型号；按最常见的 ILI9341
 * 初始化序列实现。若上板花屏/不亮，先确认控制器（ST7735/ILI9341）。
 *
 * 文字显示：从参考工程 LCD_Hardware_SPI 移植了 LCD_ShowChar/LCD_ShowString/
 * LCD_ShowIntNum/LCD_ShowFloatNum/LCD_Printf 和 LCD_Data.c 字库；
 * 底层仍走本文件的软件 SPI + 显存窗口，不用 TI MSPM0 的 DL_SPI/GPIO。
 * 字库含 ASCII（6x12/8x16/12x24/16x32）和参考工程提供的 UTF-8 中文点阵。
 */
#ifndef LCD_ILI9341_H
#define LCD_ILI9341_H

#include <stdint.h>
#include "board_config.h"   /* USE_HORIZONTAL：LCD 方向四档（0/1 竖屏，2/3 横屏） */

#ifdef __cplusplus
extern "C" {
#endif

/* 屏幕方向由 Config/board_config.h 的 USE_HORIZONTAL 决定（同官方 lcd_init.h 的约定）：
   0/1 = 竖屏 240x320；2/3 = 横屏 320x240。改那一个宏即可，LCD_W/H 与 0x36 自动跟着变。 */
#if (USE_HORIZONTAL == 0) || (USE_HORIZONTAL == 1)
#define LCD_W 240u
#define LCD_H 320u
#elif (USE_HORIZONTAL == 2) || (USE_HORIZONTAL == 3)
#define LCD_W 320u
#define LCD_H 240u
#else
#error "USE_HORIZONTAL invalid: use 0/1=portrait or 2/3=landscape (Config/board_config.h)"
#endif

/* 常用色（RGB565）。 */
#define LCD_BLACK   0x0000u
#define LCD_WHITE   0xFFFFu
#define LCD_RED     0xF800u
#define LCD_GREEN   0x07E0u
#define LCD_BLUE    0x001Fu
#define LCD_YELLOW  0xFFE0u

/* 参考工程 LCD.h 的短颜色名，与 LCD_xxx 是同一组 RGB565 色值。 */
#define WHITE       0xFFFFu
#define BLACK       0x0000u
#define BLUE        0x001Fu
#define BRED        0xF81Fu
#define GRED        0xFFE0u
#define GBLUE       0x07FFu
#define RED         0xF800u
#define MAGENTA     0xF81Fu
#define GREEN       0x07E0u
#define CYAN        0x7FFFu
#define YELLOW      0xFFE0u
#define BROWN       0xBC40u
#define BRRED       0xFC07u
#define GRAY        0x8430u
#define DARKBLUE    0x01CFu
#define LIGHTBLUE   0x7D7Cu
#define GRAYBLUE    0x5458u
#define LIGHTGREEN  0x841Fu
#define LGRAY       0xC618u
#define LGRAYBLUE   0xA651u
#define LBBLUE      0x2B12u

/* sizey / FontSize 参数取值（字号 = 点阵高度，单位像素）。 */
#define LCD_6X12    12
#define LCD_8X16    16
#define LCD_12X24   24
#define LCD_16X32   32

/* mode 参数取值：0 覆盖背景（用 bc 填满字模框），1 透明叠加（只画前景）。 */
#define LCD_modeoff 0
#define LCD_modeon  1

/* 图形接口（原工程保留不变）。 */
void LCD_Init(void);
void LCD_Fill(uint16_t color);
void LCD_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void LCD_DrawPixel(uint16_t x, uint16_t y, uint16_t color);

/*
 * 文字接口（从参考工程 LCD.c 移植，底层改用本驱动的软件 SPI）。
 * 坐标 (x, y) 是文字左上角；超出屏幕的部分自动裁剪，不做换行/滚屏。
 * LCD_ShowIntNum 的 len 是显示宽度（前导 0 显示为空格）；
 * LCD_ShowFloatNum 的 len 是总位数（含固定 2 位小数，不含小数点），如 len=4 显示 "12.34"。
 */
void LCD_ShowChar(uint16_t x, uint16_t y, uint8_t num, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode);
void LCD_ShowString(uint16_t X, uint16_t Y, const char *String, uint16_t fc, uint16_t bc, uint8_t sizey, uint8_t mode);
void LCD_ShowIntNum(uint16_t x, uint16_t y, uint16_t num, uint8_t len, uint16_t fc, uint16_t bc, uint8_t sizey);
void LCD_ShowFloatNum(uint16_t x, uint16_t y, float num, uint8_t len, uint16_t fc, uint16_t bc, uint8_t sizey);
void LCD_Printf(int16_t X, int16_t Y, uint16_t fc, uint16_t bc, uint8_t FontSize, uint8_t mode, const char *format, ...);

#ifdef __cplusplus
}
#endif

#endif /* LCD_ILI9341_H */
