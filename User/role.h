/**
  * 角色层：采集节点 / 电机节点 / 网关 三选一（编译期）
  *
  * 官方实验 12/13 是同一份节点工程用 NODE_1 / NODE_2 切换角色，
  * 网关是独立工程。本工程合成一份代码，用 APP_ROLE_* 三选一：
  *
  *   采集节点 NODE1：RS485 温湿度 + PC0 光照 + PC1 烟雾 → LoRa255 上报 JSON（5s）
  *   电机节点 NODE2：LoRa255 收 {"cmd":"motor","value":"x"} → 0xFA 步进电机 → 状态回报
  *   网关 GATEWAY  ：LoRa255 收节点 JSON → 4G/MQTT 上云；下行 led/com0/motor 分发
  *
 * 分工：
 *   main.c 只负责标准外设库初始化 + 调 Role_Init()/Role_Task()；
 *   role.c 决定初始化哪些模块、跑哪些周期任务、怎么处理下行；
 *   角色、链路、周期和平台参数统一在 User/CompetitionConfig.h 修改。
 *
 * 业务函数索引（都在 User/role.c）：
 *   role_uplink()            把 JSON 交给当前 LoRa/ZigBee 链路
 *   node1_report()           采集节点：取温湿度/光照/烟雾 -> 组 JSON -> 上报
 *   node2_report()           电机节点：把电机状态组成 JSON 回报
 *   gw_publish()             网关：把缓存的节点数据组成属性数组 -> MQTT
 *   Role_Init()              当前角色的初始化入口（main 调用）
 *   Role_Task()              当前角色的周期任务（主循环调用）
 *   Role_OnLoRaRx()          LoRa 收到 JSON 的回调
 *   Role_OnMqttDownlink()    MQTT 下行命令回调（网关角色）
 *   Role_ApplyDownlink()     网关解析 led/com0/motor 并执行
  */
#ifndef __ROLE_H
#define __ROLE_H

#include <stdint.h>
#include <stdbool.h>
#include "CompetitionConfig.h"   /* 比赛配置总表（User/CompetitionConfig.h） */

/* ==================== 角色选择（三选一，只能有一个为 1）==================== */
/* 默认角色、链路、上报周期、MQTT/LoRa/WiFi/ZigBee/NB 现场参数都在
   User/CompetitionConfig.h；这里只做合法性检查，不再重复定义。 */

#if (APP_ROLE_NODE1 + APP_ROLE_NODE2 + APP_ROLE_GATEWAY) != 1
#error "APP_ROLE_NODE1 / APP_ROLE_NODE2 / APP_ROLE_GATEWAY 必须恰好有一个为 1"
#endif

/**
  * 函    数：按角色初始化各模块（main() 中在 RadioLink_Init() 之后调用）
  */
void Role_Init(void);

/**
  * 函    数：按角色跑周期任务（主循环每轮调用）
  */
void Role_Task(void);

/**
  * 函    数：LoRa 收到一帧 JSON（由 lora.c 回调）
  */
void Role_OnLoRaRx(const char *json, uint16_t len);

/**
  * 函    数：4G/MQTT 收到平台下行 JSON（由 cell.c 回调）
  */
void Role_OnMqttDownlink(const char *json);

/**
  * 函    数：ADC 按键事件（电机节点用；其他角色忽略）
  */
void Role_OnAdcKey(uint8_t key_code);

/**
  * 函    数：角色名（"NODE1" / "NODE2" / "GATEWAY"）
  */
const char *Role_Name(void);

/**
  * 函    数：打印当前角色、模块开关、各模块状态（CLI `role` 命令）
  */
void Role_Print(void);

/**
  * 函    数：角色自检：角色宏唯一性、各模块自检结果汇总
  * 返 回 值：0 = 全过；非 0 = 失败项编号
  */
int Role_SelfTest(void);

#endif /* __ROLE_H */
