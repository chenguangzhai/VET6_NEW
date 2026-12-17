/**
  * 自定义上行数据组包（2026-12-17）
  *
  * CLOUD_PAYLOAD_MODE=2 时由 CloudPayload_BuildUplink() 调用。
  * 字段表 g_uplink_fields[] 由 tools/config_editor 生成到 User/uplink_gen.c。
  * 第一版只映射节点已经上报的字段（不新增传感器采集）。
  */
#ifndef __UPLINK_CUSTOM_H
#define __UPLINK_CUSTOM_H

#include <stdint.h>

/**
  * 函    数：按生成的字段表把节点 JSON 组为上行 payload
  * 参    数：items 节点 JSON 原文数组；n 条数；buf/cap 输出
  * 返 回 值：写入长度（不含 NUL）；0 = 没启用/没有字段/缓冲不够
  */
uint16_t UplinkCustom_Build(const char *const *items, uint8_t n,
                            char *buf, uint16_t cap);

#endif /* __UPLINK_CUSTOM_H */
