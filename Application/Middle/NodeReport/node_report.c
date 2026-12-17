/**
  * 节点上报字段扩展实现
  */
#include "node_report.h"
#include "node_report_gen.h"

#include "buzzer.h"
#include "json_util.h"
#include "CompetitionConfig.h"

#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>        /* atof */
#include <string.h>

/**
  * 取一个字段的值字符串。
  * 返 回 值：true = value 已写入；false = 用字段自己的默认值
  */
static bool node_rpt_value(const node_rpt_field_t *f, char *value, uint16_t cap)
{
    if ((f == NULL) || (value == NULL) || (cap == 0U))
    {
        return false;
    }
    value[0] = '\0';

#if BOARD_HAS_BUZZER
    if (f->source == NODE_RPT_SRC_BUZZER)
    {
        (void)snprintf(value, cap, "%s", Buzzer_IsOn() ? "1" : "0");
        return true;
    }
#else
    if (f->source == NODE_RPT_SRC_BUZZER)
    {
        return false;               /* 板子没接蜂鸣器，回落默认值 */
    }
#endif
    if ((f->source == NODE_RPT_SRC_CUSTOM) && (f->handler != NULL))
    {
        return f->handler(value, cap);
    }
    return false;
}

/**
  * 函    数：在基础 JSON 上追加配置字段，输出新的上报 JSON
  */
uint16_t NodeReport_Build(const char *base, uint8_t node,
                          char *buf, uint16_t cap)
{
    cJSON *root;
    uint8_t i;
    uint8_t added = 0U;
    char *out;
    uint16_t len;

    if ((base == NULL) || (buf == NULL) || (cap == 0U))
    {
        return 0U;
    }
    buf[0] = '\0';

    root = cJSON_Parse(base);
    if ((root == NULL) || !cJSON_IsObject(root))
    {
        if (root != NULL) { cJSON_Delete(root); }
        return 0U;
    }

    for (i = 0U; i < g_node_rpt_count; i++)
    {
        const node_rpt_field_t *f = &g_node_rpt_fields[i];
        char value[JSON_VAL_MAX];
        const char *text;

        if ((f->enabled == 0U) || (f->name == NULL) || (f->name[0] == '\0'))
        {
            continue;
        }
        if ((f->node != NODE_RPT_NODE_ANY) && (f->node != node))
        {
            continue;                   /* 不属于本节点 */
        }
        if (cJSON_GetObjectItemCaseSensitive(root, f->name) != NULL)
        {
            continue;                   /* 基础 JSON 已有该字段，不覆盖 */
        }

        if (node_rpt_value(f, value, (uint16_t)sizeof(value)))
        {
            text = value;
        }
        else
        {
            text = f->default_value;
        }
        if ((text == NULL) || (text[0] == '\0'))
        {
            continue;                   /* 没值也没默认值 → 不输出 */
        }

        if (f->type == NODE_RPT_TYPE_NUMBER)
        {
            if (!cJSON_IsNumber(cJSON_AddNumberToObject(root, f->name, atof(text))))
            {
                cJSON_Delete(root);
                return 0U;
            }
        }
        else if (!cJSON_IsString(cJSON_AddStringToObject(root, f->name, text)))
        {
            cJSON_Delete(root);
            return 0U;
        }
        added++;
    }

    out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (out == NULL)
    {
        return 0U;
    }
    len = (uint16_t)strlen(out);
    if ((len == 0U) || (len >= cap))
    {
        cJSON_free(out);
        return 0U;
    }
    memcpy(buf, out, len + 1U);
    cJSON_free(out);
    (void)added;
    return len;
}
