/**
  * 云平台 payload 适配层实现
  *
  * 现场协议如果和官方实验 13 不同：在下面加一个 `#elif CLOUD_PAYLOAD_MODE == N` 分支
  * （或改现有分支），再把 User/CompetitionConfig.h 的 CLOUD_PAYLOAD_MODE 改成 N；
  * role.c / 4G / WiFi 三处都不用动（两边共用本层输出）。
  */
#include "cloud_payload.h"

#include "CompetitionConfig.h"
#include "json_util.h"

#include <stdio.h>
#include <string.h>

/* ==================== 模式 0：官方实验13 JSON 属性数组 ==================== */
#if CLOUD_PAYLOAD_MODE == 0

/**
  * 函    数：把节点 JSON 展开成官方属性数组 [{"id":"Temp","value":"25.2"},...]
  * 参    数：见头文件
  * 返 回 值：见头文件
  */
uint16_t CloudPayload_BuildUplink(const char *const *items, uint8_t n,
                                  char *buf, uint16_t cap)
{
    return Json_BuildProperty(items, n, buf, cap);
}

/**
  * 函    数：组官方状态回传 [{"id":"<id>","value":"<value>"}]
  * 参    数：见头文件
  * 返 回 值：见头文件
  */
uint16_t CloudPayload_BuildState(const char *id, unsigned value,
                                 char *buf, uint16_t cap)
{
    int k;

    if ((id == NULL) || (buf == NULL) || (cap == 0U))
    {
        return 0U;
    }
    k = snprintf(buf, (size_t)cap, "[{\"id\":\"%s\",\"value\":\"%u\"}]", id, value);
    if ((k <= 0) || ((uint16_t)k >= cap))
    {
        return 0U;
    }
    return (uint16_t)k;
}

/**
  * 函    数：解析下行（兼容官方数组与扁平对象两种形状）
  * 参    数：见头文件
  * 返 回 值：见头文件
  */
bool CloudPayload_ParseDownlink(const char *json, char *led, char *com0,
                                char *motor, uint16_t cap)
{
    return Json_ParseDownlink(json, led, com0, motor, cap);
}

/* ==================== 模式 1：旧自建网页扁平 JSON ==================== */
#elif CLOUD_PAYLOAD_MODE == 1

/**
  * 函    数：把节点 JSON 转成旧网页 Tools/Web/index.html 认的扁平格式
  * 参    数：见头文件
  * 返 回 值：见头文件
  * 注    意：网页 renderData() 只认顶层小写字段 data.temp/humi/light 等；
  *           从节点 JSON 取 Temp/Hum/ILL/SMOKE 拼成
  *           {"device_id":1,"temp":25.2,"humi":60.0,"light":520,"smoke":100}
  *           （值不加引号让网页按数字解析）；四个字段都没取到就返回 0。
  */
uint16_t CloudPayload_BuildUplink(const char *const *items, uint8_t n,
                                  char *buf, uint16_t cap)
{
    char t[JSON_VAL_MAX];
    char h[JSON_VAL_MAX];
    char l[JSON_VAL_MAX];
    char s[JSON_VAL_MAX];
    bool got_t;
    bool got_h;
    bool got_l;
    bool got_s;
    int  k;

    if ((items == NULL) || (n == 0U) || (items[0] == NULL) ||
        (buf == NULL) || (cap == 0U))
    {
        return 0U;
    }
    t[0] = '\0'; h[0] = '\0'; l[0] = '\0'; s[0] = '\0';
    got_t = Json_GetString(items[0], "Temp",  t, (uint16_t)sizeof(t));
    got_h = Json_GetString(items[0], "Hum",   h, (uint16_t)sizeof(h));
    got_l = Json_GetString(items[0], "ILL",   l, (uint16_t)sizeof(l));
    got_s = Json_GetString(items[0], "SMOKE", s, (uint16_t)sizeof(s));

    if (!got_t && !got_h && !got_l && !got_s)
    {
        return 0U;
    }
    k = snprintf(buf, (size_t)cap,
                 "{\"device_id\":1,\"temp\":%s,\"humi\":%s,\"light\":%s,\"smoke\":%s}",
                 got_t ? t : "0", got_h ? h : "0", got_l ? l : "0", got_s ? s : "0");
    if ((k <= 0) || ((uint16_t)k >= cap))
    {
        return 0U;
    }
    return (uint16_t)k;
}

/**
  * 函    数：组扁平状态回传 {"<id>":<value>}
  * 参    数：见头文件
  * 返 回 值：见头文件
  */
uint16_t CloudPayload_BuildState(const char *id, unsigned value,
                                 char *buf, uint16_t cap)
{
    int k;

    if ((id == NULL) || (buf == NULL) || (cap == 0U))
    {
        return 0U;
    }
    k = snprintf(buf, (size_t)cap, "{\"%s\":%u}", id, value);
    if ((k <= 0) || ((uint16_t)k >= cap))
    {
        return 0U;
    }
    return (uint16_t)k;
}

/**
  * 函    数：解析下行（网页/测试脚本仍用数组 [{"id":"led","value":"50"}]，两种都兼容）
  * 参    数：见头文件
  * 返 回 值：见头文件
  */
bool CloudPayload_ParseDownlink(const char *json, char *led, char *com0,
                                char *motor, uint16_t cap)
{
    return Json_ParseDownlink(json, led, com0, motor, cap);
}

#else
#error "CLOUD_PAYLOAD_MODE invalid (use 0=official array, 1=flat web)"
#endif

/**
  * 函    数：当前 payload 模式短名（调试用）
  * 参    数：无
  * 返 回 值：静态字符串
  */
const char *CloudPayload_ModeName(void)
{
#if CLOUD_PAYLOAD_MODE == 0
    return "official-array";
#elif CLOUD_PAYLOAD_MODE == 1
    return "flat-web";
#else
    return "unknown";
#endif
}
