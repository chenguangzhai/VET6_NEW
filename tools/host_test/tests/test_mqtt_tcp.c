/**
  * MQTT纯软件回归：验证 CONNECT/SUBSCRIBE/短 PUBLISH 以及变长剩余长度编码。
  */
#include "test_util.h"
#include "mqtt_tcp.h"

int main(void)
{
    int r = MqttTcp_SelfTest();

    CHECK_INT_EQ(r, 0);
    TEST_REPORT("test_mqtt_tcp");
}
