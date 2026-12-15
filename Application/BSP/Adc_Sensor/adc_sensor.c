/**
  * 模拟量传感器：光照（PC0/ADC1_IN10）+ 烟雾（PC1/ADC1_IN11）
  *
  * 官方依据：节点工程 HARDWARE/ADC_SENSOR/adc_sensor.c
  *   光照 0~10V 变送器，板上 20k/10k 分压 ⇒ 传感器电压 = ADC 电压 × 3
  *        lux = vol(V) × 3 × (200000 / 10)
  *   烟雾 4~20mA 经 160Ω 采样
  *        mA  = vol(mV) / 160
  *        ppm = (mA - 4) × 10000 / 16
  *
  * 与官方实现的区别（方案 §3.2 已定）：
  *   官方每次读都阻塞轮询 8 次；这里用标准外设库把 ADC1 配成连续扫描 + DMA，
  *   循环刷新 g_adc_dma_buf[]，本模块每 20ms 取一次最新值做 8 点滑动平均。
  */
#include "adc_sensor.h"
#include "board.h"
#include "uart_app.h"

#if ADC_SENSOR_ENABLE

/* ADC1 连续扫描 DMA 目标，按 Rank1/2/3 对应 PC0/PC1/PC2。 */
volatile uint16_t g_adc_dma_buf[ADC_DMA_CH_NUM];

/* 采样节拍与平滑窗口 */
#define ADC_SENSOR_TICK_MS      20U
#define ADC_SENSOR_AVG_N        8U

static uint16_t s_avg[ADC_DMA_CH_NUM][ADC_SENSOR_AVG_N];
static uint8_t  s_avg_pos;
static uint8_t  s_avg_fill;
static uint16_t s_raw[ADC_DMA_CH_NUM];      /* 平滑后的原始值 */
static uint16_t s_mv[ADC_DMA_CH_NUM];
static uint32_t s_lux;
static uint16_t s_smoke;
static uint32_t s_last_ms;
static uint8_t  s_started;

/* ==================== 换算（纯函数，自检也用它） ==================== */

static uint16_t adc_raw_to_mv(uint16_t raw)
{
    uint32_t mv = (uint32_t)raw * ADC_SENSOR_VREF_MV;
    mv /= ADC_SENSOR_FULL;
    if (mv > ADC_SENSOR_VREF_MV)
    {
        mv = ADC_SENSOR_VREF_MV;
    }
    return (uint16_t)mv;
}

/* 光照：mv → lx。传感器电压 = ADC 电压 × 3，10V 对应 200000 lx。 */
static uint32_t adc_mv_to_lux(uint16_t mv)
{
    uint32_t lux = (uint32_t)mv * 3U;          /* 传感器 mV */
    lux = lux * ADC_SENSOR_LUX_MAX;            /* × 200000 */
    lux /= 10000U;                             /* ÷ 10000mV */
    if (lux > ADC_SENSOR_LUX_MAX)
    {
        lux = ADC_SENSOR_LUX_MAX;
    }
    return lux;
}

/* 烟雾：mv → ppm。160Ω 采样，4mA=0ppm，20mA=10000ppm。 */
static uint16_t adc_mv_to_smoke(uint16_t mv)
{
    uint32_t ma_x1000 = (uint32_t)mv * 1000U / 160U;   /* mA × 1000 */
    uint32_t ppm;

    if (ma_x1000 <= 4000U)
    {
        return 0;                                       /* 低于 4mA：断线/预热，按 0 处理 */
    }
    ppm = (ma_x1000 - 4000U) * (ADC_SENSOR_SMOKE_MAX / 16U);
    ppm /= 1000U;
    if (ppm > ADC_SENSOR_SMOKE_MAX)
    {
        ppm = ADC_SENSOR_SMOKE_MAX;
    }
    return (uint16_t)ppm;
}

/* ==================== 接口 ==================== */

/**
  * 函    数：清空滑动平均/换算结果并确保 ADC 硬件已经启动
  * 参    数：无
  * 返 回 值：无
  * 注    意：不清 s_started（main 已先调用 Adc_HwInit），重复调用安全。
  */
void Adc_Sensor_Init(void)
{
    uint8_t i;
    uint8_t j;

    for (i = 0; i < ADC_DMA_CH_NUM; i++)
    {
        s_avg[i][0] = 0;
        for (j = 1; j < ADC_SENSOR_AVG_N; j++)
        {
            s_avg[i][j] = 0;
        }
        s_raw[i] = 0;
        s_mv[i] = 0;
    }
    s_avg_pos = 0;
    s_avg_fill = 0;
    s_lux = 0;
    s_smoke = 0;
    s_last_ms = Board_Millis();
    /* 注意：这里不清 s_started —— main.c 已先调过 Adc_HwInit()，清掉会停掉任务 */

    Adc_HwInit();
}

/**
  * 函    数：ADC 硬件启动（自校准 + 循环 DMA），与角色无关
 * 说    明：main.c 在 Uart_Init() 之后无条件调用一次，内部用标准外设库配置 ADC1/DMA1。
  *           电机节点（NODE2）不开采集任务，但 ADC 按键要用到同一份 DMA 缓冲，
  *           所以这一步不能只放在 NODE1 的 Role_Init 里。
  *           static 防重入：二次校准会停掉 ADC，让 DMA 停在半路。
  */
void Adc_HwInit(void)
{
    static uint8_t s_hw_ok;

    if (s_hw_ok != 0U)
    {
        return;
    }

    {
        GPIO_InitTypeDef gpio;
        ADC_InitTypeDef adc;
        DMA_InitTypeDef dma;

        RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOC | RCC_APB2Periph_ADC1, ENABLE);
        RCC_AHBPeriphClockCmd(RCC_AHBPeriph_DMA1, ENABLE);
        RCC_ADCCLKConfig(RCC_PCLK2_Div6);

        /* PC0/PC1/PC2 同一组模拟输入，供 ADC 连续扫描。 */
        gpio.GPIO_Pin = ADC_LUX_Pin | ADC_SMOKE_Pin | ADC_KEY_Pin;
        gpio.GPIO_Mode = GPIO_Mode_AIN;
        gpio.GPIO_Speed = GPIO_Speed_2MHz;
        GPIO_Init(GPIOC, &gpio);

        DMA_DeInit(DMA1_Channel1);
        dma.DMA_PeripheralBaseAddr = (uint32_t)&ADC1->DR;
        dma.DMA_MemoryBaseAddr = (uint32_t)g_adc_dma_buf;
        dma.DMA_DIR = DMA_DIR_PeripheralSRC;
        dma.DMA_BufferSize = ADC_DMA_CH_NUM;
        dma.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
        dma.DMA_MemoryInc = DMA_MemoryInc_Enable;
        dma.DMA_PeripheralDataSize = DMA_PeripheralDataSize_HalfWord;
        dma.DMA_MemoryDataSize = DMA_MemoryDataSize_HalfWord;
        dma.DMA_Mode = DMA_Mode_Circular;
        dma.DMA_Priority = DMA_Priority_Low;
        dma.DMA_M2M = DMA_M2M_Disable;
        DMA_Init(DMA1_Channel1, &dma);
        DMA_Cmd(DMA1_Channel1, ENABLE);

        ADC_DeInit(ADC1);
        adc.ADC_Mode = ADC_Mode_Independent;
        adc.ADC_ScanConvMode = ENABLE;
        adc.ADC_ContinuousConvMode = ENABLE;
        adc.ADC_ExternalTrigConv = ADC_ExternalTrigConv_None;
        adc.ADC_DataAlign = ADC_DataAlign_Right;
        adc.ADC_NbrOfChannel = ADC_DMA_CH_NUM;
        ADC_Init(ADC1, &adc);
        ADC_RegularChannelConfig(ADC1, ADC_Channel_10, 1U, ADC_SampleTime_239Cycles5);
        ADC_RegularChannelConfig(ADC1, ADC_Channel_11, 2U, ADC_SampleTime_239Cycles5);
        ADC_RegularChannelConfig(ADC1, ADC_Channel_12, 3U, ADC_SampleTime_239Cycles5);
        ADC_DMACmd(ADC1, ENABLE);
        ADC_Cmd(ADC1, ENABLE);

        ADC_ResetCalibration(ADC1);
        while (ADC_GetResetCalibrationStatus(ADC1) != RESET)
        {
        }
        ADC_StartCalibration(ADC1);
        while (ADC_GetCalibrationStatus(ADC1) != RESET)
        {
        }
        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
    }
    s_started = 1;
    s_hw_ok = 1;
}

/**
  * 函    数：周期采集任务：每 20ms 把 ADC DMA 最新值加入 8 点平均并换算
  * 参    数：无
  * 返 回 值：无
  * 注    意：非阻塞，主循环每圈调用；每次把三个通道的最新原始值压入滑动窗口，
  *           计算平均值后更新 s_lux / s_smoke。
  */
void Adc_Sensor_Task(void)
{
    uint32_t now = Board_Millis();
    uint8_t  i;
    uint32_t sum;

    if (!s_started)
    {
        return;
    }
    if ((now - s_last_ms) < ADC_SENSOR_TICK_MS)
    {
        return;
    }
    s_last_ms = now;

    for (i = 0; i < ADC_DMA_CH_NUM; i++)
    {
        s_avg[i][s_avg_pos] = g_adc_dma_buf[i];
    }
    s_avg_pos = (uint8_t)((s_avg_pos + 1U) % ADC_SENSOR_AVG_N);
    if (s_avg_fill < ADC_SENSOR_AVG_N)
    {
        s_avg_fill++;
    }

    for (i = 0; i < ADC_DMA_CH_NUM; i++)
    {
        uint8_t k;
        sum = 0;
        for (k = 0; k < s_avg_fill; k++)
        {
            sum += s_avg[i][k];
        }
        s_raw[i] = (uint16_t)(sum / s_avg_fill);
        s_mv[i] = adc_raw_to_mv(s_raw[i]);
    }

    s_lux = adc_mv_to_lux(s_mv[ADC_IDX_LUX]);
    s_smoke = adc_mv_to_smoke(s_mv[ADC_IDX_SMOKE]);
}

/**
  * 函    数：读取指定通道的滤波后原始值（0~4095）
  * 参    数：idx = ADC_IDX_LUX / ADC_IDX_SMOKE / ADC_IDX_KEY
  * 返 回 值：原始 ADC 值；还没完成第一轮滤波时直接返回 DMA 瞬时值
  */
uint16_t Adc_Sensor_Raw(uint8_t idx)
{
    if (idx >= ADC_DMA_CH_NUM)
    {
        return 0;
    }
    /* 还没跑过一轮 Task 时直接给 DMA 的瞬时值，便于上电自检立刻有数 */
    if (s_avg_fill == 0U)
    {
        return g_adc_dma_buf[idx];
    }
    return s_raw[idx];
}

/**
  * 函    数：把指定通道的原始值换算成 ADC 引脚电压（mV）
  * 参    数：idx 通道下标
  * 返 回 值：0~3300mV（按 VDDA=3.3V 线性换算）
  */
uint16_t Adc_Sensor_Mv(uint8_t idx)
{
    if (idx >= ADC_DMA_CH_NUM)
    {
        return 0;
    }
    return adc_raw_to_mv(Adc_Sensor_Raw(idx));
}

/**
  * 函    数：读取换算后的光照强度
  * 参    数：无
  * 返 回 值：0~200000 lx（由 PC0 电压按 20k/10k 分压比例计算并限幅）
  */
uint32_t Adc_Sensor_Lux(void)
{
    return s_lux;
}

/**
  * 函    数：读取换算后的烟雾浓度
  * 参    数：无
  * 返 回 值：0~10000 ppm（由 PC1 的 4~20mA 电流换算并限幅）
  */
uint16_t Adc_Sensor_SmokePpm(void)
{
    return s_smoke;
}

/**
  * 函    数：对电压/光照/烟雾换算做纯算法自检（不访问硬件）
  * 参    数：无
  * 返 回 值：0 = 全部通过；1~7 = 对应检查项失败编号
  */
int Adc_Sensor_SelfTest(void)
{
    /* 1：raw→mV 的两个端点与中点 */
    if (adc_raw_to_mv(0) != 0U)                        { return 1; }
    if (adc_raw_to_mv(ADC_SENSOR_FULL) > ADC_SENSOR_VREF_MV) { return 1; }
    if (adc_raw_to_mv(2048) < 1640U || adc_raw_to_mv(2048) > 1660U) { return 1; }

    /* 2：0V → 0 lx */
    if (adc_mv_to_lux(0) != 0U)                        { return 2; }
    /* 3：10V 传感器（ADC 侧 3333mV，但 VDDA 只有 3300mV，按 3300 算 ≈198000 lx） */
    if (adc_mv_to_lux(3300) < 197000U || adc_mv_to_lux(3300) > 199000U) { return 3; }
    /* 4：限幅 */
    if (adc_mv_to_lux(5000) != ADC_SENSOR_LUX_MAX)     { return 4; }

    /* 5：4mA → 640mV → 0ppm */
    if (adc_mv_to_smoke(640) != 0U)                    { return 5; }
    /* 6：20mA → 3200mV → 10000ppm */
    if (adc_mv_to_smoke(3200) != ADC_SENSOR_SMOKE_MAX) { return 6; }
    /* 7：超量程限幅 + 断线(0mV)按 0 处理 */
    if (adc_mv_to_smoke(4000) != ADC_SENSOR_SMOKE_MAX) { return 7; }
    if (adc_mv_to_smoke(0) != 0U)                      { return 7; }

    return 0;
}

#else  /* ADC_SENSOR_ENABLE == 0 */

/* ADC_SENSOR_ENABLE=0 时的空实现。 */
void Adc_Sensor_Init(void) { }
void Adc_Sensor_Task(void) { }
uint16_t Adc_Sensor_Raw(uint8_t idx) { (void)idx; return 0; }
uint16_t Adc_Sensor_Mv(uint8_t idx) { (void)idx; return 0; }
uint32_t Adc_Sensor_Lux(void) { return 0; }
uint16_t Adc_Sensor_SmokePpm(void) { return 0; }
int Adc_Sensor_SelfTest(void) { return 0; }

#endif /* ADC_SENSOR_ENABLE */
