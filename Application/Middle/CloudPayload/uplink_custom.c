/**
  * 自定义上行数据组包实现
  */
#include "uplink_custom.h"
#include "uplink_gen.h"

#include "json_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define UPLINK_NODE_ANY     0U
#define UPLINK_NODE_N1      1U
#define UPLINK_NODE_N2      2U
#define UPLINK_NODE_GW      3U

#define UPLINK_TYPE_STRING  0U
#define UPLINK_TYPE_NUMBER  1U

/** 把一段文本追加到输出缓冲（保留 NUL） */
static bool uplink_append(char *buf, uint16_t cap, uint16_t *len, const char *text)
{
    size_t need;
    size_t remain;

    if ((buf == NULL) || (cap == 0U) || (len == NULL) || (text == NULL))
    {
        return false;
    }
    need = strlen(text);
    if ((size_t)*len >= (size_t)cap)
    {
        return false;
    }
    remain = (size_t)cap - (size_t)*len;
    if (need >= remain)       /* 至少留一个 NUL */
    {
        return false;
    }
    memcpy(buf + *len, text, need + 1U);
    *len = (uint16_t)(*len + need);
    return true;
}

/** 追加 JSON 字符串（带引号并转义必要字符） */
static bool uplink_append_string(char *buf, uint16_t cap, uint16_t *len, const char *text)
{
    size_t i;

    if (!uplink_append(buf, cap, len, "\""))
    {
        return false;
    }
    for (i = 0U; text != NULL && text[i] != '\0'; i++)
    {
        char esc[8];
        const char *p = esc;
        unsigned char ch = (unsigned char)text[i];

        switch (ch)
        {
        case '"':  p = "\\\""; break;
        case '\\': p = "\\\\"; break;
        case '\b': p = "\\b";  break;
        case '\f': p = "\\f";  break;
        case '\n': p = "\\n";  break;
        case '\r': p = "\\r";  break;
        case '\t': p = "\\t";  break;
        default:
            if (ch < 0x20U)
            {
                (void)snprintf(esc, sizeof(esc), "\\u%04X", (unsigned)ch);
            }
            else
            {
                esc[0] = (char)ch;
                esc[1] = '\0';
            }
            p = esc;
            break;
        }
        if (!uplink_append(buf, cap, len, p))
        {
            return false;
        }
    }
    return uplink_append(buf, cap, len, "\"");
}

/** 简单判断是否是完整数字串（给 number 类型用） */
static bool uplink_is_number(const char *text)
{
    char *end = NULL;
    double v;

    if ((text == NULL) || (*text == '\0'))
    {
        return false;
    }
    v = strtod(text, &end);
    if ((end == NULL) || (*end != '\0'))
    {
        return false;
    }
    (void)v;
    return true;
}

/** 节点来源过滤：NODE2 帧含 "motor"，其余按 NODE1 处理；网关状态当前不在 items 里 */
static bool uplink_node_match(const char *json, uint8_t node)
{
    bool is_n2;

    if ((json == NULL) || (node == UPLINK_NODE_GW))
    {
        return false;
    }
    if (node == UPLINK_NODE_ANY)
    {
        return true;
    }
    is_n2 = (strstr(json, "\"motor\"") != NULL);
    return (node == UPLINK_NODE_N2) ? is_n2 : (!is_n2);
}

/**
  * 从节点帧里取一个字段：按字段表顺序找第一个匹配节点且有值的帧。
  * 找不到时用字段自己的默认值。
  */
static bool uplink_get_value(const char *const *items, uint8_t n,
                             const uplink_field_t *f, char *out, uint16_t cap)
{
    uint8_t i;

    if ((items == NULL) || (f == NULL) || (out == NULL) || (cap == 0U))
    {
        return false;
    }
    out[0] = '\0';
    for (i = 0U; i < n; i++)
    {
        char value[JSON_VAL_MAX];

        if (!uplink_node_match(items[i], f->node))
        {
            continue;
        }
        value[0] = '\0';
        if (Json_GetString(items[i], f->source, value, (uint16_t)sizeof(value)) &&
            (value[0] != '\0'))
        {
            (void)snprintf(out, cap, "%s", value);
            return true;
        }
    }
    if ((f->default_value != NULL) && (f->default_value[0] != '\0'))
    {
        (void)snprintf(out, cap, "%s", f->default_value);
        return true;
    }
    return false;
}

/** 追加字段值：string 加引号，number 裸输出（非法数字回落到字符串） */
static bool uplink_append_value(char *buf, uint16_t cap, uint16_t *len,
                                const char *value, uint8_t type)
{
    if ((type == UPLINK_TYPE_NUMBER) && uplink_is_number(value))
    {
        return uplink_append(buf, cap, len, value);
    }
    return uplink_append_string(buf, cap, len, value);
}

/**
  * 函    数：按生成的字段表把节点 JSON 组为上行 payload
  */
uint16_t UplinkCustom_Build(const char *const *items, uint8_t n,
                            char *buf, uint16_t cap)
{
    uint16_t len = 0U;
    uint8_t i;
    bool first = true;

#if !UPLINK_ENABLED
    (void)items; (void)n; (void)buf; (void)cap; (void)len; (void)i; (void)first;
    return 0U;
#else
    if ((buf == NULL) || (cap == 0U) || (g_uplink_count == 0U))
    {
        return 0U;
    }
    buf[0] = '\0';

    if (UPLINK_FORMAT == UPLINK_FORMAT_ARRAY)
    {
        if (!uplink_append(buf, cap, &len, "["))
        {
            return 0U;
        }
        for (i = 0U; i < g_uplink_count; i++)
        {
            char value[JSON_VAL_MAX];

            if ((g_uplink_fields[i].enabled == 0U) ||
                !uplink_get_value(items, n, &g_uplink_fields[i], value, (uint16_t)sizeof(value)))
            {
                continue;
            }
            if (!first && !uplink_append(buf, cap, &len, ","))
            {
                return 0U;
            }
            first = false;
            if (!uplink_append(buf, cap, &len, "{\"id\":") ||
                !uplink_append_string(buf, cap, &len, g_uplink_fields[i].out) ||
                !uplink_append(buf, cap, &len, ",\"value\":") ||
                !uplink_append_value(buf, cap, &len, value, g_uplink_fields[i].type) ||
                !uplink_append(buf, cap, &len, "}"))
            {
                return 0U;
            }
        }
        if (first || !uplink_append(buf, cap, &len, "]"))
        {
            return 0U;
        }
    }
    else
    {
        if (!uplink_append(buf, cap, &len, "{"))
        {
            return 0U;
        }
        if ((UPLINK_DEVICE_ID != NULL) && (UPLINK_DEVICE_ID[0] != '\0'))
        {
            if (!uplink_append(buf, cap, &len, "\"device_id\":") ||
                !uplink_append(buf, cap, &len, UPLINK_DEVICE_ID) ||
                !uplink_append(buf, cap, &len, ","))
            {
                return 0U;
            }
        }
        for (i = 0U; i < g_uplink_count; i++)
        {
            char value[JSON_VAL_MAX];

            if ((g_uplink_fields[i].enabled == 0U) ||
                !uplink_get_value(items, n, &g_uplink_fields[i], value, (uint16_t)sizeof(value)))
            {
                continue;
            }
            if (!first && !uplink_append(buf, cap, &len, ","))
            {
                return 0U;
            }
            first = false;
            if (!uplink_append_string(buf, cap, &len, g_uplink_fields[i].out) ||
                !uplink_append(buf, cap, &len, ":") ||
                !uplink_append_value(buf, cap, &len, value, g_uplink_fields[i].type))
            {
                return 0U;
            }
        }
        if (first || !uplink_append(buf, cap, &len, "}"))
        {
            return 0U;
        }
    }
    return len;
#endif
}
