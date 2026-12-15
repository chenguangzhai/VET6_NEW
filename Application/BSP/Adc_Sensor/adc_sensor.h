/**
  * 官方实验 13 的模拟量传感器：光照(PC0/ADC1_IN10) + 烟雾(PC1/ADC1_IN11)
  *
  * 官方依据：节点工程 HARDWARE/ADC_SENSOR/adc_sensor.c
  *   光照：0~10V 变送器，板上一级 20k/10k 分压 ⇒ 传感器电压 = ADC 电压 × 3
  *         lux = vol × 3 × (200000 / 10)，量程 0~200000 lx
  *   烟雾：4~20mA 经 160Ω（10Ω + 150Ω）采样
  *         mA  = vol / 160 × 1000
  *         ppm = (mA - 4) × 10000 / (20 - 4)，量程 0~10000 ppm
  *
 * 与官方实现的区别（有意为之）：
 *   硬件由 Adc_HwInit() 用标准外设库配置成三通道连续扫描 + DMA 循环，
 *   Adc_Sensor_Task() 每 20ms 取一次 DMA 最新值做 8 点滑动平均，换算结果限幅。
  *
 * 依赖：DMA1_Channel1，DMA 目标缓冲 g_adc_dma_buf[]，顺序 = Rank 顺序。
  */
#ifndef __ADC_SENSOR_H
#define __ADC_SENSOR_H

#include <stdint.h>
#include <stdbool.h>

/* 1 = 启用；0 = 整个模块编成空函数 */
#define ADC_SENSOR_ENABLE       1

#define ADC_DMA_CH_NUM          3U

/* DMA 缓冲下标（必须与 adc.c 的 Rank 顺序一致：Rank1=CH10, Rank2=CH11, Rank3=CH12） */
#define ADC_IDX_LUX             0U      /* PC0 / ADC1_IN10 */
#define ADC_IDX_SMOKE           1U      /* PC1 / ADC1_IN11 */
#define ADC_IDX_KEY             2U      /* PC2 / ADC1_IN12（ADC 按键，见 adc_key.c） */

#define ADC_SENSOR_VREF_MV      3300U   /* 板级 VDDA = 3.3V */
#define ADC_SENSOR_FULL         4095U

/* 光照换算：vol(mV) × 3 × 20 = lux  (200000/10 = 20000，再乘分压 3) */
#define ADC_SENSOR_LUX_MAX      200000UL
/* 烟雾换算：4mA→0ppm，20mA→10000ppm，160Ω 采样 */
#define ADC_SENSOR_SMOKE_MAX    10000U

/**
  * 函    数：模拟量传感器初始化
 * 说    明：用标准外设库配置 PC0/PC1/PC2 为模拟输入、ADC1 三通道连续扫描和
 *           DMA1_Channel1，并完成 ADC 自校准。
  */
/**
  * 函    数：ADC 硬件启动（校准 + 循环 DMA），与角色无关，重复调用为空操作
 * 说    明：main.c 在 Uart_Init() 之后无条件调用一次（NODE2 按键也依赖它）
  */
void Adc_HwInit(void);

/**
  * 函    数：初始化采集模块（复位滤波/换算状态并确保硬件已启动）
  */
void Adc_Sensor_Init(void);

/**
  * 函    数：周期任务（主循环调用，内部 20ms 节拍 + 8 点滑动平均）
  */
void Adc_Sensor_Task(void);

/**
  * 函    数：取 DMA 最新原始值（0~4095）
  * 参    数：idx = ADC_IDX_LUX / ADC_IDX_SMOKE / ADC_IDX_KEY
  */
uint16_t Adc_Sensor_Raw(uint8_t idx);

/**
  * 函    数：取某通道的滤波后电压（mV）
  */
uint16_t Adc_Sensor_Mv(uint8_t idx);

/**
  * 函    数：光照（lx，0~200000）
  */
uint32_t Adc_Sensor_Lux(void);

/**
  * 函    数：烟雾（ppm，0~10000）
  */
uint16_t Adc_Sensor_SmokePpm(void);

/* ADC1 连续扫描 DMA 目标：Rank1=PC0、Rank2=PC1、Rank3=PC2。 */
extern volatile uint16_t g_adc_dma_buf[ADC_DMA_CH_NUM];

/**
  * 函    数：换算自检（不碰硬件）
  * 返 回 值：0 = 全过；非 0 = 第几项失败
  *              1 raw→mV    2 光照 0V    3 光照满量程    4 光照限幅
  *              5 烟雾 4mA  6 烟雾 20mA  7 烟雾限幅
  */
int Adc_Sensor_SelfTest(void);

#endif /* __ADC_SENSOR_H */
