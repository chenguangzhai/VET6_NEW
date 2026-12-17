/**
  * 宿主测试：自定义下行命令 {"cmd":"...","value":"...","target":"..."} 的解析与组包
  */
#include <stdio.h>
#include <string.h>

#include "json_util.h"
#include "cloud_payload.h"
#include "test_util.h"

int main(void)
{
    json_cmd_t cmd;
    char buf[128];
    uint16_t n;

    /* 正常：蜂鸣器 → NODE2 */
    CHECK(Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"1\",\"target\":\"n2\"}", &cmd));
    CHECK_STR_EQ(cmd.cmd, "buzzer");
    CHECK_STR_EQ(cmd.value, "1");
    CHECK_STR_EQ(cmd.target, "n2");

    /* target 省略时输出空串（由网关默认 gw） */
    CHECK(Json_ParseCommand("{\"cmd\":\"led\",\"value\":\"50\"}", &cmd));
    CHECK_STR_EQ(cmd.cmd, "led");
    CHECK_STR_EQ(cmd.value, "50");
    CHECK_STR_EQ(cmd.target, "");

    /* 四种命令 + 各个 target；value 数字也接受 */
    CHECK(Json_ParseCommand("{\"cmd\":\"led\",\"value\":50,\"target\":\"gw\"}", &cmd));
    CHECK_STR_EQ(cmd.value, "50");
    CHECK(Json_ParseCommand("{\"cmd\":\"com0\",\"value\":\"0\",\"target\":\"all\"}", &cmd));
    CHECK_STR_EQ(cmd.target, "all");
    CHECK(Json_ParseCommand("{\"cmd\":\"motor\",\"value\":\"-1\",\"target\":\"n2\"}", &cmd));
    CHECK_STR_EQ(cmd.value, "-1");
    CHECK(Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"0\",\"target\":\"n1\"}", &cmd));
    CHECK(Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"1\",\"target\":\"all\"}", &cmd));

    /* 自定义命令：不在内置四个里也接受（由生成命令表/DlCustom_Dispatch 决定是否有人处理） */
    CHECK(Json_ParseCommand("{\"cmd\":\"fan\",\"value\":\"1\",\"target\":\"gw\"}", &cmd));
    CHECK_STR_EQ(cmd.cmd, "fan");
    CHECK(Json_ParseCommand("{\"cmd\":\"fan\",\"value\":\"anything\",\"target\":\"n2\"}", &cmd));
    CHECK_STR_EQ(cmd.value, "anything");

    /* 非法：内置命令取值越界 / 非法 target / 空值 / 缺 value / 空命令名 */
    CHECK(!Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"2\",\"target\":\"n2\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"led\",\"value\":\"101\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"com0\",\"value\":\"2\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"motor\",\"value\":\"3\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"motor\",\"value\":\"0\",\"target\":\"n3\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"\",\"target\":\"n2\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"buzzer\",\"target\":\"n2\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"\",\"value\":\"1\",\"target\":\"n2\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"buzz\\\"er\",\"value\":\"1\",\"target\":\"n2\"}", &cmd));

    /* 官方数组 / 旧扁平对象 / 火灾告警扁平对象都不是自定义 cmd 格式 */
    CHECK(!Json_ParseCommand("[{\"id\":\"led\",\"value\":\"50\"}]", &cmd));
    CHECK(!Json_ParseCommand("{\"led\":\"50\"}", &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"fire_alarm\",\"status\":\"on\"}", &cmd));
    CHECK(!Json_ParseCommand("null", &cmd));
    CHECK(!Json_ParseCommand(NULL, &cmd));
    CHECK(!Json_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"1\"}", NULL));

    /* 旧 Json_ParseDownlink 不应把新格式当作有效旧数组 */
    {
        char led[JSON_VAL_MAX];
        char com0[JSON_VAL_MAX];
        char motor[JSON_VAL_MAX];
        CHECK(!Json_ParseDownlink("{\"cmd\":\"buzzer\",\"value\":\"1\",\"target\":\"n2\"}",
                                  led, com0, motor, JSON_VAL_MAX));
    }

    /* 组包 + 往返 */
    n = Json_BuildCommand("buzzer", "1", "n2", buf, (uint16_t)sizeof(buf));
    CHECK_INT_EQ(n, strlen(buf));
    CHECK_STR_EQ(buf, "{\"cmd\":\"buzzer\",\"value\":\"1\",\"target\":\"n2\"}");
    CHECK(Json_ParseCommand(buf, &cmd));
    CHECK_STR_EQ(cmd.cmd, "buzzer");
    CHECK_STR_EQ(cmd.value, "1");
    CHECK_STR_EQ(cmd.target, "n2");

    /* 组包失败：缓冲不足 / 非法 token */
    buf[0] = 'X';
    CHECK_INT_EQ(Json_BuildCommand("buzzer", "1", "n2", buf, 8U), 0);
    CHECK_STR_EQ(buf, "");
    CHECK_INT_EQ(Json_BuildCommand("buzzer", "1", "n\"2", buf, (uint16_t)sizeof(buf)), 0);
    CHECK_INT_EQ(Json_BuildCommand(NULL, "1", "n2", buf, (uint16_t)sizeof(buf)), 0);

    /* CloudPayload 适配层透传同一套解析/组包 */
    CHECK(CloudPayload_ParseCommand("{\"cmd\":\"buzzer\",\"value\":\"1\",\"target\":\"n1\"}", &cmd));
    CHECK_STR_EQ(cmd.target, "n1");
    n = CloudPayload_BuildCommand("motor", "0", "n2", buf, (uint16_t)sizeof(buf));
    CHECK(n > 0U);
    CHECK(CloudPayload_ParseCommand(buf, &cmd));
    CHECK_STR_EQ(cmd.cmd, "motor");
    CHECK_STR_EQ(cmd.target, "n2");

    TEST_REPORT("test_json_cmd");
}
