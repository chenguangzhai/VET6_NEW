/**
  * MQTT 3.1.1 精简客户端（跑在 ESP-12F 透传 TCP 链路之上）
  *
  * ==================== 为什么单独写这一个文件 ====================
  *   正式上云走 4G EC600M 的 AT+QMT* 指令（cell.c/ec600m.c）；本测试桥手上只有
  *   ESP-12F WiFi，链路是 STA 透传（CIPMODE=1），TCP 上跑的是**二进制 MQTT 帧**，
  *   不能再走 JSON 分帧器。所以这里实现最小 MQTT 客户端：CONNECT / SUBSCRIBE /
  *   PUBLISH(QoS0) / PINGREQ，解析 CONNACK / SUBACK / PINGRESP / PUBLISH，把服务端
  *   下行 PUBLISH 的 payload 原样交给注册的回调（role.c 的 Role_OnLinkDownlink）。
  *
  * ==================== 状态流 ====================
  *   IDLE(等 WiFi ready) → CONN(发 CONNECT 等 CONNACK) → SUB(发 SUBSCRIBE 等 SUBACK)
  *        → READY（周期 PUBLISH / PINGREQ）；任一步超时重试 3 次回 IDLE；
  *        WiFi 掉线或 90s 无服务端报文 → 回 IDLE 重连。
  *
  * ==================== 非阻塞口径 ====================
  *   Task 只推进定时器和重发，单次不等待；收包在 Esp12 回调里逐字节喂给解析器，
  *   不阻塞。单帧上限 MQTT_TCP_PKT_MAX(512)，与 ESP12_FRAME_MAX 对齐。
  */
#ifndef __MQTT_TCP_H
#define __MQTT_TCP_H

#include <stdint.h>
#include <stdbool.h>

/* 上行 PUBLISH 之外，解析下来的服务端下行 payload 交给这个回调 */
void MqttTcp_SetRxHandler(void (*cb)(const uint8_t *data, uint16_t len));

/** 清状态；在 RadioLink_Init 之后、WiFi 建链前调用 */
void MqttTcp_Init(void);

/** 主循环每圈调用：推进重连/重发/PING 定时器 */
void MqttTcp_Task(void);

/** 是否已完成 CONNACK + SUBACK，可以发布 */
bool MqttTcp_Ready(void);

/** 把一条 JSON 按 PUB_TOPIC 封成 MQTT PUBLISH(QoS0) 交给 WiFi 发送 */
bool MqttTcp_Publish(const char *payload);

/** ESP-12F 透传收到的原始字节流入口（直接挂到 RadioLink 的 WiFi 回调） */
void MqttTcp_OnRx(const uint8_t *data, uint16_t len);

/** 状态短名，调试用 */
const char *MqttTcp_StateStr(void);

/** 纯软件自检：剩余长度编解码 + CONNECT/SUBSCRIBE/PUBLISH 组包（不碰串口） */
int MqttTcp_SelfTest(void);

#endif /* __MQTT_TCP_H */
