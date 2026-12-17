/**
  * 节点上报字段扩展（2026-12-17）
  *
  * 在 Json_BuildSensor()/Json_BuildMotor() 生成的固定 JSON 上，按配置生成器
  * 生成的字段表 g_node_rpt_fields[] 追加自定义字段，再做 LoRa 上报。
  * 这样 NODE1 可以把“蜂鸣器真实状态”回传给网关，进而上云/网页显示。
  */
#ifndef __NODE_REPORT_H
#define __NODE_REPORT_H

#include <stdint.h>
#include <stdbool.h>

/* 字段来源（生成表里的 source 字段） */
#define NODE_RPT_SRC_BUZZER      0U   /* 内置：读 Buzzer_IsOn() */
#define NODE_RPT_SRC_CUSTOM      1U   /* 手写 handler（node_report_actions.c） */

/* 节点归属 */
#define NODE_RPT_NODE_ANY        0U
#define NODE_RPT_NODE_N1         1U
#define NODE_RPT_NODE_N2         2U

/**
  * 函    数：在基础 JSON 上追加配置字段，输出新的上报 JSON
  * 参    数：base 基础 JSON（如 {"Temp":"25.2",...}）；node 当前节点（N1/N2）；
  *           buf/cap 输出缓冲
  * 返 回 值：写入长度（不含 NUL）；0 = 失败
  * 注    意：无启用字段时原样输出 base（便于未配置时行为不变）。
  */
uint16_t NodeReport_Build(const char *base, uint8_t node,
                          char *buf, uint16_t cap);

#endif /* __NODE_REPORT_H */
