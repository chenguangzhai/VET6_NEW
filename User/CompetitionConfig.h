/**
  * 函    数：比赛现场配置总表（以后要改的东西先看这里）
  * 说    明：本文件放在 User 文件夹，和 main.c / role.c 在一起。
  *           只要换赛场、换队伍编号、换平台账号或换模块，就改这一个文件；
  *           各驱动头文件不再重复写这些默认值，避免改了一处忘了另一处。
  *
  * 改完配置后：
  *   1. 在 Keil 里 Rebuild（角色和链路宏改完后要重新烧录）；
  *   2. 串口助手 115200 看启动日志，或敲 `role` / `cell` / `lora` / `link` 核对；
  *   3. 节点的角色、链路要和网关匹配（NODE1 采集、NODE2 电机、GATEWAY 网关）。
  */
#ifndef __COMPETITION_CONFIG_H
#define __COMPETITION_CONFIG_H

/* ==================== 一、当前固件角色（三选一，恰好一个为 1） ==================== */
/* 也可以不改这里，直接在 Keil 的 C/C++ Define 里传 -DAPP_ROLE_NODE1=0 ... 覆盖。
   采集节点 NODE1：温湿度/光照/烟雾 -> LoRa 上报（官方实验 13 节点 1）
   电机节点 NODE2：LoRa 收命令 -> RS485 步进电机（官方实验 13 节点 2）
   网关 GATEWAY  ：LoRa 汇聚 -> 4G/MQTT 上云，并转发下行（官方实验 13 网关） */
#ifndef APP_ROLE_NODE1
#define APP_ROLE_NODE1          0
#endif
#ifndef APP_ROLE_NODE2
#define APP_ROLE_NODE2          0
#endif
#ifndef APP_ROLE_GATEWAY
#define APP_ROLE_GATEWAY        1
#endif

/* ==================== 上云链路 / 调试模式开关（编译期固定） ==================== */
/* CLOUD_VIA_WIFI：网关的云出口选择（三选一，优先级 WiFi > NB > 4G）。
   三条链路共用同一份 payload（格式见 CLOUD_PAYLOAD_MODE）、同一 broker/topic。

   1 = WiFi ESP-12F（USART2，STA 透传 + mqtt_tcp.c 精简 MQTT 客户端）——最高优先级
       （但 BOARD_HAS_WIFI=0 屏蔽后本项不生效，自动落到 NB / 4G）
   0 = 若 LINK_USE_NB=1 → NB-IoT BC260Y（UART4，备用云出口，见下面 LINK_USE_NB）
       否则 BOARD_HAS_4G=1 → 4G EC600M（UART4，正式比赛默认）
       否则 → 无云出口（WiFi/4G 都被屏蔽且没选 NB；只缓存/本地）

   改完必须重新编译烧录；节点/网关的 LoRa/ZigBee 链路与此无关。 */
#ifndef CLOUD_VIA_WIFI
#define CLOUD_VIA_WIFI          0
#endif

/* CLOUD_PAYLOAD_MODE：上云 JSON 协议格式（4G/WiFi 共用；适配层在
   Application/Middle/CloudPayload/cloud_payload.c）。现场协议变了就改这里/加模式：

    0 = 官方实验13 属性数组 [{"id":"Temp","value":"25.2"},...]（默认，正赛）
    1 = 旧自建网页 Tools/Web/index.html 的扁平格式 {"device_id":1,"temp":25.2,...}
    2 = VET6 配置生成器自定义上行（User/uplink_custom.json → uplink_gen.h/.c）

    三种模式的上下行都由 cloud_payload.c 集中处理，role.c 不直接拼 JSON。 */
#ifndef CLOUD_PAYLOAD_MODE
#define CLOUD_PAYLOAD_MODE      0
#endif

/* WIFI_AT_PASSTHROUGH：1 = USART1(PC 助手) ↔ USART2(ESP-12F) 逐字节透传（官方实验 7-1
   口径），PC 直接手发 AT 看原始回应；此模式跳过 CLI/Role/MQTT 业务，仅调试用。
   正常比赛/上云必须为 0。 */
#ifndef WIFI_AT_PASSTHROUGH
#define WIFI_AT_PASSTHROUGH     0
#endif

/* ==================== 板载外设有无（按本节点实际焊接/接线设置） ==================== */
/* 0 = 本节点没接这个模块 → main 不初始化、也不跑它的 Task（省得打印 not found / 空读超时）。
   1 = 有（VET6 比赛板默认全 1）。练手板/缺件时把没接的设 0。
   能自动探测的（开关=1 时）：W25Q16 读 JEDEC、RX8010 读 I2C、RC522 读版本、EC600M 的 AT 应答
     → 初始化失败就自动当“没接”处理（RC522 不跑 Task；4G 连续 AT 无响应进 ABSENT 停止重试）。
   只能靠开关的：LCD、触摸、蜂鸣器、CAN（初始化只是配 MCU 自己的 GPIO/外设，回读不到在不在）。
   I2C2 上只有 RX8010，所以 I2C2 初始化/扫描跟 BOARD_HAS_RTC 一起走。
   2026-12-17：WiFi / 4G 两个无线模块也纳入开关——BOARD_HAS_WIFI / BOARD_HAS_4G = 0 即“屏蔽”：
   不初始化对应驱动、不跑它的 Task、RadioLink 对应槽位也不再选它（用于没接/不想用/只想用备用链路）。
   ⚠ 屏蔽优先于云出口选择：BOARD_HAS_WIFI=0 时即使 CLOUD_VIA_WIFI=1 也不走 WiFi，实际按
   LINK_USE_NB=1→NB，否则 BOARD_HAS_4G=1→4G；都没有则无云出口。 */
#ifndef BOARD_HAS_FLASH
#define BOARD_HAS_FLASH         1
#endif
#ifndef BOARD_HAS_RTC
#define BOARD_HAS_RTC           1
#endif
#ifndef BOARD_HAS_LCD
#define BOARD_HAS_LCD           1
#endif
#ifndef BOARD_HAS_TOUCH
#define BOARD_HAS_TOUCH         1
#endif
#ifndef BOARD_HAS_CAN
#define BOARD_HAS_CAN           1
#endif
#ifndef BOARD_HAS_BUZZER
#define BOARD_HAS_BUZZER        1
#endif
#ifndef BOARD_HAS_RC522
#define BOARD_HAS_RC522         1
#endif
#ifndef BOARD_HAS_WIFI
#define BOARD_HAS_WIFI          1
#endif
#ifndef BOARD_HAS_4G
#define BOARD_HAS_4G            1
#endif

/* ==================== 二、无线槽位选择（编译期固定） ==================== */
/* 三个槽位各组二选一（三选二），都靠选通脚切换，同一时刻只能开一个：
     USART2：WiFi(ESP-12F) / 蓝牙(RC6621A)  → CLOUD_VIA_WIFI 或 LINK_USE_BLE
     USART3：LoRa(255MESH) / ZigBee(E18)    → LINK_USE_ZIGBEE
     UART4 ：4G(EC600M) / NB-IoT(BC260Y)    → LINK_USE_NB
   当前实际生效的是谁，串口敲 `link` 看 effective 行；改完必须重新编译 + 烧录。 */

/* 0 = LoRa（255MESH 模块），1 = ZigBee（E18 模块）。

   改完必须重新编译 + 烧录，烧进去就固定；节点与网关必须用同一个值。
   想看当前烧进去的值：串口敲 `link`。 */
#ifndef LINK_USE_ZIGBEE
#define LINK_USE_ZIGBEE         0
#endif

/* LINK_USE_BLE：1 = 蓝牙主从备用演示（RC6621A，USART2，PB0=1）；0 = 不用蓝牙（默认）。
   ⚠ 蓝牙与 WiFi 共用 USART2：LINK_USE_BLE=1 时 CLOUD_VIA_WIFI 必须为 0（否则 #error）。
   打开后本固件不跑 LoRa/ZigBee/云平台等正式业务，只跑官方实验 8-2 等价的蓝牙主从演示：
     GATEWAY 角色 = 主机（扫描/按 MAC 连接）；NODE1/NODE2 角色 = 从机（开广播等主机连）。
     KEY1 发 "+LED1 ON"、KEY2 发 "+LED1 OFF"，对端收到后控制自己的 LED1。
   仅 1 主 1 从点对点（固定从机 MAC），不能同时接两个节点，也不是自动数据上报链路。 */
#ifndef LINK_USE_BLE
#define LINK_USE_BLE            0
#endif

/* LINK_USE_NB：1 = UART4 给 NB-IoT BC260Y（PB2=1），网关的备用云出口。
   在 CLOUD_VIA_WIFI=0 时，网关自动上云（gw_publish / 下行）改走 NB：
     上行 → RadioLink_Send(RL_MOD_NB) = Nb_Publish；下行 +QMTRECV → Role_OnLinkDownlink。
   0 = UART4 给 4G EC600M（默认，正式上云）。
   ⚠ NB 与 4G 共用 UART4，二选一；NB 与 WiFi 不共用串口。若 CLOUD_VIA_WIFI=1 同时开，
     仍优先走 WiFi 上云，NB 只占槽位不参与上云（要 NB 上云请把 CLOUD_VIA_WIFI 设为 0）。
   ⚠ 需要真实 NB SIM 卡与 NB 信号覆盖；BC260Y 驱动仍有“待实物核对”的 AT 命令，未上板验证。 */
#ifndef LINK_USE_NB
#define LINK_USE_NB             0
#endif

/* 互斥检查：蓝牙/WiFi 都占 USART2，不能同时开（WiFi 被 BOARD_HAS_WIFI=0 屏蔽时不算冲突） */
#if LINK_USE_BLE && CLOUD_VIA_WIFI && BOARD_HAS_WIFI
#error "LINK_USE_BLE=1 与 CLOUD_VIA_WIFI=1 冲突：蓝牙与 WiFi 共用 USART2，只能二选一"
#endif

/* ==================== 三、4G / MQTT 平台参数 ==================== */
/* 以下默认值是官方实验 13 的平台参数，正式比赛前改成赛场给的账号和 Topic。 */
#define CELL_MQTT_HOST          "113.249.110.7"                  /* MQTT 服务器 IP */
#define CELL_MQTT_PORT          "1883"                           /* MQTT 端口（字符串） */
#define CELL_MQTT_CLIENT_ID     "S&ZNWLSXYJPT01&152&12"          /* MQTT ClientID / 设备名 */
#define CELL_MQTT_USER          "admin"                          /* MQTT 用户名 */
#define CELL_MQTT_PASS          "admin123"                       /* MQTT 密码 */
#define CELL_MQTT_PUB_TOPIC     "/152/ZNWLSXYJPT01/property/post" /* 上行属性 Topic */
#define CELL_MQTT_SUB_TOPIC     "/152/ZNWLSXYJPT01/function/get"  /* 下行命令 Topic */

/* ==================== 四、LoRa 网络参数 ==================== */
/* 24 位网络 ID，节点与网关必须一致；默认按官方字节 0x000000。
   烧录后可用串口 `lora info` 读回确认。 */
#define LORA_NETWORK_ID         0x000000UL

/* ==================== 五、WiFi（ESP-12F，USART2，STA 唯一模式） ==================== */
/* 2026-12-16：AP 分支已从 esp12.c 彻底删除，驱动只剩 STA。
   WiFi 上云时（CLOUD_VIA_WIFI=1）连下面的热点，TCP 目标是第三节的官方 MQTT broker。
   现场把下面两行改成实际热点名/密码；仓库里保持占位符，真实密码不要提交。 */
#define ESP12_STA_SSID          "your-ssid"          /* TODO 现场改成路由器/热点名 */
#define ESP12_STA_PWD           "your-password"      /* TODO 现场改成实际密码 */
#define ESP12_TCP_SERVER_IP     "113.249.110.7"      /* 官方 MQTT broker（与 4G 同一台） */
#define ESP12_TCP_SERVER_PORT   1883U                /* MQTT TCP 端口 */

/* ==================== 六、ZigBee（E18，USART3） ==================== */
#define ZIGBEE_DEF_DEVTYPE      0U                   /* 0=协调器，1=路由器，2=终端，3=休眠终端 */
#define ZIGBEE_DEF_PANID        0x1A2B               /* 默认 PANID */

/* ==================== 七、NB-IoT（BC260Y，UART4，备用云出口） ==================== */
/* 默认值与第三节 4G 的官方平台一致（同一 broker / 同一设备身份 / 同一 Topic）；
   现场平台换了就一起改。APN 按 NB SIM 卡运营商改（移动 CMNET / 联通 UNINET / 电信 CTNET）。 */
#define NB_APN                  "CMNET"               /* 移动 CMNET / 联通 UNINET / 电信 CTNET */
#define NB_MQTT_HOST            "113.249.110.7"       /* 与 CELL_MQTT_HOST 一致（官方平台） */
#define NB_MQTT_PORT            "1883"                /* 与 CELL_MQTT_PORT 一致 */
#define NB_MQTT_CLIENT_ID       "S&ZNWLSXYJPT01&152&12"       /* 与 CELL_MQTT_CLIENT_ID 一致 */
#define NB_MQTT_USER            "admin"               /* 与 CELL_MQTT_USER 一致 */
#define NB_MQTT_PASS            "admin123"            /* 与 CELL_MQTT_PASS 一致 */
#define NB_MQTT_PUB_TOPIC       "/152/ZNWLSXYJPT01/property/post" /* 与 CELL_MQTT_PUB_TOPIC 一致 */
#define NB_MQTT_SUB_TOPIC       "/152/ZNWLSXYJPT01/function/get"  /* 与 CELL_MQTT_SUB_TOPIC 一致 */

/* ==================== 八、业务周期 / 从站地址 ==================== */
/* 采集节点、电机节点、网关的上报周期（毫秒）。官方默认 5s。 */
#define ROLE_NODE_REPORT_MS     5000U
#define ROLE_MOTOR_REPORT_MS    5000U
#define ROLE_GATEWAY_PUB_MS     5000U

/* RS485 / Modbus 从站地址（现场拨码/模块不同时改这里） */
#define SENSOR_ADDR_AIR         0x01U
#define RELAY_ADDR              0x01U

/* RS485 轮询周期（毫秒） */
#define SENSOR_POLL_MS          1000U
#define RELAY_POLL_MS           1000U

/* 说明：CLOUD_VIA_WIFI=1 时，mqtt_tcp.c 用第三节的 CELL_MQTT_*（官方 clientID/topic/
   账号）连 ESP12_TCP_SERVER_IP:PORT，与 4G 路径完全同一份配置、同一格式（官方数组）。
   两者只是传输层不同（EC600M AT+QMT vs ESP8266 透传二进制 MQTT），业务层 role.c 共用。 */

#endif /* __COMPETITION_CONFIG_H */
