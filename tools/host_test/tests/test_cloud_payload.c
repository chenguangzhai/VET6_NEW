/**
  * 宿主测试：云平台 payload 适配层（cloud_payload.c）
  * 按 CLOUD_PAYLOAD_MODE 编两遍：
  *   mode 0 = 官方属性数组 [{"id":"Temp","value":"25.2"},...]
  *   mode 1 = 旧网页扁平格式 {"device_id":1,"temp":25.2,...}
  * 下行解析两种形状都要兼容（官方数组 / 扁平对象），与模式无关。
  */
#include <stdio.h>
#include <string.h>

#include "test_util.h"
#include "cloud_payload.h"
#include "CompetitionConfig.h"

#if CLOUD_PAYLOAD_MODE == 0
#define TEST_NAME "test_cloud_payload_mode0"
#elif CLOUD_PAYLOAD_MODE == 2
#define TEST_NAME "test_cloud_payload_mode2"
#else
#define TEST_NAME "test_cloud_payload_mode1"
#endif

static char out[512];

int main(void)
{
    static const char *items[2];
    uint16_t n;

    items[0] = "{\"Temp\":\"25.2\",\"Hum\":\"60.0\",\"ILL\":\"520\",\"SMOKE\":\"100\"}";
    items[1] = "{\"motor\":\"0\"}";

#if CLOUD_PAYLOAD_MODE == 1
    CHECK_STR_EQ(CloudPayload_ModeName(), "flat-web");

    n = CloudPayload_BuildUplink(items, 2U, out, (uint16_t)sizeof(out));
    CHECK_INT_EQ(n, strlen(out));
    CHECK_STR_EQ(out,
                 "{\"device_id\":1,\"temp\":25.2,\"humi\":60.0,"
                 "\"light\":520,\"smoke\":100}");

    /* 状态回传：扁平 */
    n = CloudPayload_BuildState("led", 50U, out, (uint16_t)sizeof(out));
    CHECK_INT_EQ(n, strlen(out));
    CHECK_STR_EQ(out, "{\"led\":50}");

    /* 只有 motor 的帧没有网页字段 → 不上报 */
    items[0] = "{\"motor\":\"0\"}";
    CHECK_INT_EQ(CloudPayload_BuildUplink(items, 1U, out, (uint16_t)sizeof(out)), 0);

    /* 缓冲不足返回 0 */
    items[0] = "{\"Temp\":\"25.2\"}";
    CHECK_INT_EQ(CloudPayload_BuildUplink(items, 1U, out, 20U), 0);
#else
    /* mode 0 = 官方数组；mode 2 = 默认生成配置（array + 字段原名），行为一致 */
#if CLOUD_PAYLOAD_MODE == 0
    CHECK_STR_EQ(CloudPayload_ModeName(), "official-array");
#elif CLOUD_PAYLOAD_MODE == 2
    CHECK_STR_EQ(CloudPayload_ModeName(), "custom-uplink");
#else
#error "unexpected CLOUD_PAYLOAD_MODE"
#endif

    n = CloudPayload_BuildUplink(items, 2U, out, (uint16_t)sizeof(out));
    CHECK_INT_EQ(n, strlen(out));
    CHECK_STR_EQ(out,
                 "[{\"id\":\"Temp\",\"value\":\"25.2\"},"
                 "{\"id\":\"Hum\",\"value\":\"60.0\"},"
                 "{\"id\":\"ILL\",\"value\":\"520\"},"
                 "{\"id\":\"SMOKE\",\"value\":\"100\"},"
                 "{\"id\":\"motor\",\"value\":\"0\"}]");

    n = CloudPayload_BuildState("led", 50U, out, (uint16_t)sizeof(out));
    CHECK_INT_EQ(n, strlen(out));
    CHECK_STR_EQ(out, "[{\"id\":\"led\",\"value\":\"50\"}]");

    items[0] = "{\"cmd\":\"motor\",\"value\":\"-1\"}";
    items[1] = "{\"Temp\":\"25.2\"}";
    n = CloudPayload_BuildUplink(items, 2U, out, (uint16_t)sizeof(out));
    CHECK_STR_EQ(out, "[{\"id\":\"Temp\",\"value\":\"25.2\"}]");

    items[0] = "{\"Temp\":\"25.2\"}";
    CHECK_INT_EQ(CloudPayload_BuildUplink(items, 1U, out, 8U), 0);
#endif

    /* 下行解析：两种形状都兼容（与模式无关） */
    {
        char led[24];
        char com0[24];
        char motor[24];

        led[0] = '\0'; com0[0] = '\0'; motor[0] = '\0';
        CHECK(CloudPayload_ParseDownlink("[{\"id\":\"led\",\"value\":\"50\"}]",
                                         led, com0, motor, (uint16_t)sizeof(led)));
        CHECK_STR_EQ(led, "50");

        led[0] = '\0'; com0[0] = '\0'; motor[0] = '\0';
        CHECK(CloudPayload_ParseDownlink(
            "{\"led\":\"50\",\"com0\":\"1\",\"motor\":\"-1\"}",
            led, com0, motor, (uint16_t)sizeof(led)));
        CHECK_STR_EQ(led, "50");
        CHECK_STR_EQ(com0, "1");
        CHECK_STR_EQ(motor, "-1");

        CHECK(!CloudPayload_ParseDownlink("{\"bogus\":\"1\"}",
                                          led, com0, motor, (uint16_t)sizeof(led)));
    }

    TEST_REPORT(TEST_NAME);
}
