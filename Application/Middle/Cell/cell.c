/**
  * 蜂窝（4G）统一入口：只保留 EC600M 后端
  *
  * 2026-12-13 按比赛板硬件清理：赛板 4G 座是 EC600M 类模组（U16，UART4），
  * 原来的 ML307C 后端是拿借测模块在 ZET6 上调试用的，赛板用不上，整个删除。
  * 以后要接第二个 4G 模组，再按「cell.h 加后端宏 + 本文件转调」的方式加回来。
  */
#include "cell.h"
#include <stddef.h>   /* NULL：CELL_ENABLE=0 时 cell.h 不再带 uart_app.h，得自己引 */

#if CELL_ENABLE

#include "ec600m.h"

/* ==================== 对外接口（全部转调 EC600M 后端） ==================== */

/**
  * 函    数：初始化 4G/MQTT 状态机（清队列/清状态，不阻塞）
  */
void Cell_Init(void)
{
    Ec600m_Init();
}

/**
  * 函    数：4G/MQTT 周期任务（主循环每圈调用，推进 AT 状态机和收发队列）
  */
void Cell_Task(void)
{
    Ec600m_Task();
}

/**
  * 函    数：查询 4G/MQTT 是否已连接并可发布
  */
bool Cell_Ready(void)
{
    return Ec600m_Ready();
}

/**
  * 函    数：把一帧 JSON 入队到 MQTT 上行（非阻塞，队列满返回 false）
  */
bool Cell_Publish(const char *json)
{
    return Ec600m_Publish(json);
}

/**
  * 函    数：注册 MQTT 下行回调（平台下发数据时在 Cell_Task 上下文调用）
  */
void Cell_SetDownlink(cell_downlink_cb_t cb)
{
    Ec600m_SetDownlink(cb);
}

/**
  * 函    数：返回当前 4G 状态机的短状态字符串（CLI 显示）
  */
const char *Cell_StateStr(void)
{
    return Ec600m_StateStr();
}

/**
  * 函    数：读取 MQTT 发布成功/出错计数
  */
void Cell_Stats(uint32_t *ok, uint32_t *err)
{
    Ec600m_Stats(ok, err);
}

/**
  * 函    数：执行 EC600M 驱动内置的纯逻辑自检
  */
int Cell_SelfTest(void)
{
    return Ec600m_SelfTest();
}

#else /* CELL_ENABLE == 0：全部编成空函数，业务代码不用改 */

/* 下面是无蜂窝模块时的占位实现：保持相同的符号和接口，不产生 AT 逻辑。 */

void Cell_Init(void)
{
}

void Cell_Task(void)
{
}

bool Cell_Ready(void)
{
    return false;
}

bool Cell_Publish(const char *json)
{
    (void)json;
    return false;
}

void Cell_SetDownlink(cell_downlink_cb_t cb)
{
    (void)cb;
}

const char *Cell_StateStr(void)
{
    return "OFF";
}

void Cell_Stats(uint32_t *ok, uint32_t *err)
{
    if (ok != NULL)
    {
        *ok = 0U;
    }
    if (err != NULL)
    {
        *err = 0U;
    }
}

int Cell_SelfTest(void)
{
    return 0; /* 后端关掉时无 AT 逻辑可验，按通过处理 */
}

#endif /* CELL_ENABLE */
