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

/* ==================== 二、USART3 无线链路（编译期固定） ==================== */
/* 0 = LoRa（255MESH 模块），1 = ZigBee（E18 模块）。
   改完必须重新编译 + 烧录，烧进去就固定；节点与网关必须用同一个值。
   想看当前烧进去的值：串口敲 `link`。 */
#ifndef LINK_USE_ZIGBEE
#define LINK_USE_ZIGBEE         0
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

/* ==================== 五、WiFi（ESP-12F，USART2） ==================== */
/* 0 = STA 客户端（连路由器/热点），1 = AP 热点 + TCP 服务器（网关常用）。
   网关做 AP 时改 AP_SSID/AP_PWD/TCP_PORT；节点做 STA 时改 STA_SSID/STA_PWD/
   TCP_SERVER_IP/TCP_SERVER_PORT，两边要配套。 */
#define ESP12_MODE_AP           0

/* STA 模式：要连的路由器/热点 和 TCP 服务器 */
#define ESP12_STA_SSID          "your-ssid"          /* TODO 现场改成路由器/热点名 */
#define ESP12_STA_PWD           "your-password"      /* TODO 现场改成实际密码 */
#define ESP12_TCP_SERVER_IP     "192.168.4.2"        /* TODO 现场改成服务器 IP */
#define ESP12_TCP_SERVER_PORT   8080U                /* TODO 现场改成服务器端口 */

/* AP 模式：本板热点和 TCP 服务器端口 */
#define ESP12_AP_SSID           "your-ap-ssid"       /* TODO 现场热点名 */
#define ESP12_AP_PWD            "your-password"      /* TODO 现场热点密码，至少 8 位 */
#define ESP12_AP_CHANNEL        1U                   /* 1..13 */
#define ESP12_AP_ENC            3U                   /* 0=OPEN，3=WPA2_PSK */
#define ESP12_TCP_PORT          8080U                /* 本机 TCP 服务器端口 */

/* ==================== 六、ZigBee（E18，USART3） ==================== */
#define ZIGBEE_DEF_DEVTYPE      0U                   /* 0=协调器，1=路由器，2=终端，3=休眠终端 */
#define ZIGBEE_DEF_PANID        0x1A2B               /* 默认 PANID */

/* ==================== 七、NB-IoT（BC260Y，UART4） ==================== */
#define NB_APN                  "CMNET"               /* 移动 CMNET / 联通 UNINET / 电信 CTNET */
#define NB_MQTT_HOST            "nb.example.com"      /* TODO 现场按比赛平台填 */
#define NB_MQTT_PORT            "1883"                /* TODO 现场按比赛平台填 */
#define NB_MQTT_CLIENT_ID       "your-clientid"       /* TODO 现场按比赛平台填 */
#define NB_MQTT_USER            "your-user"           /* TODO 现场按比赛平台填 */
#define NB_MQTT_PASS            "your-pass"           /* TODO 现场按比赛平台填 */
#define NB_MQTT_PUB_TOPIC       "your/up/topic"       /* TODO 现场按比赛平台填 */
#define NB_MQTT_SUB_TOPIC       "your/down/topic"     /* TODO 现场按比赛平台填 */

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

/* ==================== 九、WiFi 上下行测试桥（ZET6 + ESP-12F 测试用） ==================== */
/* 0 = 正常比赛固件；1 = 测试桥：只走 WiFi，PC 当平台/节点对端，不要求 LoRa/4G。
   本分支 feat/wifi-test-bridge 默认 1（测试态）；要正式固件请切回 main 分支。
   若在测试分支要临时编正式固件，把这里改回 0 或 Keil Define 传 TEST_WIFI_BRIDGE=0。 */
#ifndef TEST_WIFI_BRIDGE
#define TEST_WIFI_BRIDGE        1
#endif

#if TEST_WIFI_BRIDGE
/* 测试桥默认用 AP 模式：板子开热点 VET6_WIFI_TEST / 12345678，PC 连热点后访问 192.168.4.1:8080。
   要改热点名/密码/端口直接改下面几行；这些只在 TEST_WIFI_BRIDGE=1 时覆盖上面的现场配置。 */
#undef ESP12_MODE_AP
#undef ESP12_AP_SSID
#undef ESP12_AP_PWD
#undef ESP12_AP_CHANNEL
#undef ESP12_AP_ENC
#undef ESP12_TCP_PORT
#define ESP12_MODE_AP           1
#define ESP12_AP_SSID           "VET6_WIFI_TEST"
#define ESP12_AP_PWD            "12345678"
#define ESP12_AP_CHANNEL        1U
#define ESP12_AP_ENC            3U
#define ESP12_TCP_PORT          8080U
#endif

#endif /* __COMPETITION_CONFIG_H */
