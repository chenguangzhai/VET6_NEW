/**
  * 宿主测试：节点上报字段扩展（蜂鸣器真实状态 / 自定义 handler）
  */
#include <stdio.h>
#include <string.h>

#include "test_util.h"
#include "node_report.h"
#include "node_report_gen.h"

/* 测试自带字段表（buzzer 启用），不链生成文件，故在这里定义表符号 */
const node_rpt_field_t g_node_rpt_fields[] =
{
    { "buzzer",  NODE_RPT_SRC_BUZZER, NODE_RPT_NODE_N1, NODE_RPT_TYPE_STRING, 1U, "0",  NULL },
    { "custom1", NODE_RPT_SRC_CUSTOM, NODE_RPT_NODE_N1, NODE_RPT_TYPE_STRING, 1U, "--", NodeReport_custom1 }
};
const uint8_t g_node_rpt_count = 2U;

/* 测试里驱动蜂鸣器状态（模拟 BSP 的真实状态源） */
static bool g_buzz_on;
bool Buzzer_IsOn(void) { return g_buzz_on; }

/* 自定义 handler：给固定值 */
bool NodeReport_custom1(char *out, uint16_t cap)
{
    (void)cap;
    (void)snprintf(out, cap, "%s", "42");
    return true;
}

int main(void)
{
    char out[256];

    /* 默认配置：buzzer 停 → "0"；custom1 → "42"（node=n1） */
    g_buzz_on = false;
    NodeReport_Build("{\"Temp\":\"25.2\"}", NODE_RPT_NODE_N1, out, (uint16_t)sizeof(out));
    CHECK(strstr(out, "\"buzzer\":\"0\"") != NULL);
    CHECK(strstr(out, "\"custom1\":\"42\"") != NULL);

    /* 蜂鸣器响 → "1" */
    g_buzz_on = true;
    NodeReport_Build("{\"Temp\":\"25.2\"}", NODE_RPT_NODE_N1, out, (uint16_t)sizeof(out));
    CHECK(strstr(out, "\"buzzer\":\"1\"") != NULL);

    /* 字段都是 node=n1，NODE2 上报不应追加 */
    g_buzz_on = true;
    NodeReport_Build("{\"motor\":\"0\"}", NODE_RPT_NODE_N2, out, (uint16_t)sizeof(out));
    CHECK(strcmp(out, "{\"motor\":\"0\"}") == 0);

    /* 基础 JSON 已有同名字段时不覆盖 */
    NodeReport_Build("{\"buzzer\":\"9\"}", NODE_RPT_NODE_N1, out, (uint16_t)sizeof(out));
    CHECK(strstr(out, "\"buzzer\":\"9\"") != NULL);
    CHECK(strstr(out, "\"buzzer\":\"1\"") == NULL);

    /* 非法基础 JSON → 返回 0 */
    CHECK_INT_EQ(NodeReport_Build("not-json", NODE_RPT_NODE_N1, out, (uint16_t)sizeof(out)), 0);

    /* 缓冲过小 → 返回 0 */
    CHECK_INT_EQ(NodeReport_Build("{\"Temp\":\"25.2\"}", NODE_RPT_NODE_N1, out, 12U), 0);

    TEST_REPORT("test_node_report");
}
