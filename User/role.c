/**
  * 文件作用：比赛业务逻辑函数（采集节点 NODE1 / 电机节点 NODE2 / 网关 GATEWAY）
  * 文件位置：User/role.c，和 main.c、CompetitionConfig.h 放在一起。
  * 现场参数：角色/链路/上报周期/MQTT 和无线参数在 User/CompetitionConfig.h。
  *
  * 官方实验 13 是「节点工程 + 网关工程」两份，这里合成一份，靠 role.h 里的
 * APP_ROLE_* 选。main.c 只做标准外设库初始化 + 调 Role_Init()/Role_Task()，
  * 具体跑哪些模块、什么节奏、收到数据怎么处理，全在这一层。
  *
  * 主要业务函数（往下搜函数名就能找到）：
  *   role_uplink()           公共出口：按当前串口 owner 选 LoRa 或 ZigBee 发送
  *   node1_report()          NODE1：取传感器数据 -> 组 {"Temp","Hum","ILL","SMOKE"} -> 上报
  *   node2_report()          NODE2：把电机状态 0/-1/1/2 组成 {"motor":"x"} -> 回报
  *   gw_publish()            GATEWAY：把节点的 JSON 转成 [{id,value}] 属性数组 -> MQTT
  *   Role_ApplyDownlink()    GATEWAY：解析旧数组/自定义下行（led/com0/motor/buzzer，按 target 路由）
  *   Role_Init()             各角色初始化入口，由 main() 调用
  *   Role_Task()             各角色周期任务，由主循环每圈调用
  *
  * 三个角色的职责（与官方 main.c 一一对应）：
  *
  *   NODE1（采集节点，官方 exp13-节点 main.c）：
  *     每 5s 把温湿度(RS485 0x01) + 光照(PC0) + 烟雾(PC1) 组成
  *     {"Temp":"25.2","Hum":"54.1","ILL":"12345","SMOKE":"678"} 经 LoRa255 上报。
  *
  *   NODE2（电机节点，官方 NODE_2）：
  *     LoRa 收 {"cmd":"motor","value":"x"} → 0xFA 协议控步进；{"cmd":"buzzer",...} → 蜂鸣器；
  *     ADC 按键 UP=回零 / DOWN=急停 / LEFT=左位 / RIGHT=右位；
  *     状态变化时回报 {"motor":"0"}（0=HOME/-1=左/1=右/2=FAULT）。
  *
  *   GATEWAY（网关，官方 exp13-网关 main.c）：
  *     LoRa 收节点 JSON → 攒 5s → cJSON 数组 → 4G/MQTT property/post；
  *     平台下行 function/get → led/com0 本地执行，motor/buzzer 按 target 转发节点。
  */
#include "role.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "adc_sensor.h"
#include "adc_key.h"
#include "sensor.h"
#include "servo_motor.h"
#include "rs485_bus.h"
#include "modbus_rtu.h"
#include "lora.h"
#include "cell.h"
#include "bc260y.h"                 /* NB-IoT BC260Y 上云（LINK_USE_NB=1，备用）：只要 Nb_StateStr，发送走 RadioLink */
#include "mqtt_tcp.h"              /* WiFi 上云（CLOUD_VIA_WIFI=1）：精简 MQTT 客户端 */
#include "radiolink.h"              /* 槽位 owner：USART3/UART4 被别的模块抢走时要停手 */
#include "zigbee.h"                 /* 只为 ZIGBEE_USER_MAX：ZigBee 单帧 64 字节上限 */
#include "ble.h"                     /* LINK_USE_BLE=1：蓝牙主从备用演示（官方实验 8-2） */
#include "board_module.h"            /* Board_ModuleReset(BOARD_MODULE_BLE)：AT 配置后复位模块 */
#include "Key.h"                     /* KEY1/KEY2 机械按键：主从演示里发 +LED1 ON/OFF */
#include "json_util.h"
#include "cloud_payload.h"          /* 上云 payload 适配层（官方数组/扁平网页，格式开关 CLOUD_PAYLOAD_MODE） */
#include "pwm_light.h"              /* 网关 led 控制的是 PA0 可调灯（TIM2_CH1） */
#include "buzzer.h"                  /* 蜂鸣器下行命令（PC9，高电平响）：定时响 或 常响直到 OFF */
#include "dl_custom.h"               /* 配置生成器生成的命令表查询 / 手写 handler 分发 */
#include "dl_gen.h"                  /* DL_FIELD_* / DL_CMD_* / 预设值宏（由配置生成器生成） */
#include "node_report.h"             /* 节点上报字段扩展（蜂鸣器真实状态 / 自定义字段） */
#include "node_report_gen.h"         /* NODE_RPT_ENABLED（由配置生成器生成） */
#include <stdlib.h>                 /* strtol：下行亮度百分比 */

#if LINK_USE_BLE
/* 蓝牙主从备用演示时 Role_Init/Role_Task 只跑 ble_ms_*，正式业务函数不再被调用，
   ARMCC 会对这些静态函数/变量报 #177-D “declared but never referenced”；只在该模式内屏蔽。 */
#pragma diag_suppress 177
#endif

/* ==================== 角色名 ==================== */

/**
  * 函    数：返回当前编译进去的角色名字符串
  * 参    数：无
  * 返 回 值："NODE1" / "NODE2" / "GATEWAY"（由 APP_ROLE_* 宏决定）
  * 注    意：供启动日志、role 命令和状态打印使用。
  */
const char *Role_Name(void)
{
#if APP_ROLE_NODE1
    return "NODE1";
#elif APP_ROLE_NODE2
    return "NODE2";
#else
    return "GATEWAY";
#endif
}

/* ==================== 上行出口（链路无关） ==================== */

/**
  * 函    数：把一帧 JSON 交给当前占着 USART3 的链路（LoRa 或 ZigBee）
  * 参    数：json 已组好的报文
  * 返 回 值：true = 已交给驱动（入队成功）
  * 说    明：以前这里硬编码 LoRa，`link select zigbee` 之后自动上报会全丢。
  *           现在按 RadioLink 的 owner 自动选路：切到谁就发谁，现场不用改代码。
  */
static bool role_uplink(const char *json)
{
    rl_mod_t m;
    uint16_t n;

    if (json == NULL)
    {
        return false;
    }
    n = (uint16_t)strlen(json);
    if (n == 0U)
    {
        return false;
    }

    m = RadioLink_Owner(RL_SLOT_LORA_ZIGBEE);
    if (m == RL_MOD_NONE)
    {
        printf("[TX] no link owner, drop\r\n");
        return false;
    }
    if ((m == RL_MOD_ZIGBEE) && ((uint32_t)n > (uint32_t)ZIGBEE_USER_MAX))
    {
        printf("[TX] zigbee %u>%u, drop\r\n", (unsigned)n, (unsigned)ZIGBEE_USER_MAX);
        return false;
    }
    /* 必须先 ready 再入队：Zigbee_Send 本身不判 ready，未入网时会静默堆在 8 深队列里，
       看起来"发送成功"其实一帧都没出去（审计 S4 记过这条）。 */
    if (!RadioLink_Ready(m))
    {
        printf("[TX] %s not ready, drop %s\r\n", RadioLink_ModName(m), json);
        return false;
    }
    if (RadioLink_Send(m, (const uint8_t *)json, n))
    {
        printf("[TX] %s %s\r\n", RadioLink_ModName(m), json);
        return true;
    }
    printf("[TX] %s not ready, drop %s\r\n", RadioLink_ModName(m), json);
    return false;
}

/* ==================== 蜂鸣器下行命令（三个角色共用） ==================== */

/**
  * 函    数：执行蜂鸣器下行值，"1" 响（10 秒自动停），其它（"0"）停
  * 参    数：value 已由 Json_ParseCommand 校验过的 "0"/"1"
  * 返 回 值：无
  * 注    意：响/停值、持续时间来自配置生成器（User/dl_gen.h 的 DL_BUZZER_PRESET_* 宏，均为字符串）。
  *           DL_BUZZER_PRESET_ONMS 为 "null" 或空串时保持常响（直到收到 "0"）；
  *           填十进制毫秒则用 Buzzer_Beep() 非阻塞固定时长响铃，由 main 的 Buzzer_Task 推进。
  *           BOARD_HAS_BUZZER=0 时只打日志不操作（Buzzer_Init 没跑，硬件不会响）。
  */
static void role_buzzer_apply(const char *value)
{
    bool on = (value != NULL) && (strcmp(value, DL_BUZZER_PRESET_ON) == 0);

#if BOARD_HAS_BUZZER
    if (on)
    {
        const char *on_ms_text = DL_BUZZER_PRESET_ONMS;

        if ((on_ms_text == NULL) || (on_ms_text[0] == '\0') ||
            (strcmp(on_ms_text, "null") == 0) || (strcmp(on_ms_text, "NULL") == 0))
        {
            Buzzer_Hold();
            printf("[ROLE] %s buzzer ON (hold until OFF)\r\n", Role_Name());
        }
        else
        {
            unsigned long ms = strtoul(on_ms_text, NULL, 10);
            uint16_t on_ms = (uint16_t)((ms > 65535UL) ? 65535UL : ms);

            Buzzer_Beep(on_ms, 1000U, 1U);
            printf("[ROLE] %s buzzer ON (auto off %ums)\r\n",
                   Role_Name(), (unsigned)on_ms);
        }
    }
    else
    {
        Buzzer_Off();
        printf("[ROLE] %s buzzer OFF\r\n", Role_Name());
    }
#else
    (void)on;
    printf("[ROLE] %s buzzer ignored (BOARD_HAS_BUZZER=0)\r\n", Role_Name());
#endif
}

/* ==================== 蓝牙主从备用演示（LINK_USE_BLE=1） ==================== */
/*
 * 定位：只做蓝牙模块本身的“主从通信”备用演示/单模块验证，**不接正式业务主链路**。
 *   - GATEWAY 角色 = 主机：按官方实验 8-2 配名称/MAC/连接间隔 → 复位生效 → 扫描 10s → 等 5s → 按从机 MAC 连接。
 *   - NODE1 / NODE2 角色 = 从机：配名称/MAC/连接间隔 → 复位生效 → AT+ADS=1,1,200 开广播等主机连。
 *   - 连上后：KEY1 发 "+LED1 ON"、KEY2 发 "+LED1 OFF"；对端收到就亮/灭自己的 LED1（同官方实验 8-2）。
 *   - AT 流程用已有的 Ble_AtCmd()（非阻塞 +++ → 命令 → 等 OK → AT+EXIT）；不用官方 delay 阻塞写法。
 *   - 打开 LINK_USE_BLE 时 Role_Init/Role_Task 只跑这套演示，LoRa/Modbus/4G/WiFi 业务都不启动。
 * 注意：官方只演示 1 主 1 从（固定从机 MAC），本演示也只能一对一连；不能同时带两个节点。
 */
#if LINK_USE_BLE

#define BLE_MS_TRY_MAX           3U      /* 每条 AT 最多试 3 次（每次等 OK 最多 400ms 由 ble.c 控制） */
#define BLE_MS_AT_TIMEOUT_MS     2500U   /* 单条 AT 从发到回到 ready 的上限（+++500+回应400+退出300） */
#define BLE_MS_REBOOT_TIMEOUT_MS 10000U  /* 复位后等驱动 boot(3s)+wake(1s) 完成的上限 */
#define BLE_MS_SCAN_WAIT_MS      5000U   /* 官方 AT+SCAN=1,10 后等 5s 再 AT+CONNECT */
#define BLE_MS_RX_BUF            48U

typedef enum
{
    BLE_MS_STAGE_CONFIG = 0,      /* 逐条发配置 AT */
    BLE_MS_STAGE_REBOOT,          /* 硬件复位，让 AT 配置生效 */
    BLE_MS_STAGE_SCAN,            /* 主机发 AT+SCAN=1,10 */
    BLE_MS_STAGE_SCAN_WAIT,       /* 等 5 秒 */
    BLE_MS_STAGE_CONNECT,         /* 主机发 AT+CONNECT=,从机 MAC */
    BLE_MS_STAGE_DONE,            /* 从机广播中 / 主机已连接：可按键发 LED 命令 */
    BLE_MS_STAGE_FAIL
} ble_ms_stage_t;

/* 主从配置完全照官方实验 8-2（名称 / 固定 MAC / 连接间隔 / 从机广播） */
#if APP_ROLE_GATEWAY
static const char *const s_ble_ms_cfg_cmds[] =
{
    "AT+NAME=RC-MASTER",
    "AT+MAC=A9:1B:3E:42:A0:FE",
    "AT+CNT_INTERVAL=20,20"
};
#else
static const char *const s_ble_ms_cfg_cmds[] =
{
    "AT+NAME=RC-SLAVE",
    "AT+MAC=A9:1B:38:9F:49:3D",
    "AT+CNT_INTERVAL=20,20",
    "AT+ADS=1,1,200"
};
#endif

#define BLE_MS_CFG_COUNT ((uint8_t)(sizeof(s_ble_ms_cfg_cmds) / sizeof(s_ble_ms_cfg_cmds[0])))

static ble_ms_stage_t s_ble_ms_stage;
static uint8_t  s_ble_ms_idx;
static uint8_t  s_ble_ms_try;
static uint8_t  s_ble_ms_waiting;   /* 1 = 一条 Ble_AtCmd 已开始，等回到 Ble_Ready */
static uint32_t s_ble_ms_t;
static char     s_ble_ms_rx[BLE_MS_RX_BUF];
static uint8_t  s_ble_ms_rxlen;

/**
  * 函    数：打印蓝牙主从演示的失败点并停在 FAIL（按复位键重来）
  */
static void ble_ms_fail(const char *where)
{
    s_ble_ms_stage = BLE_MS_STAGE_FAIL;
    s_ble_ms_waiting = 0U;
    printf("[BLE-MS] FAIL at %s (idx=%u/%u), reply=%s\r\n",
           where, (unsigned)s_ble_ms_idx, (unsigned)BLE_MS_CFG_COUNT, Ble_LastReply());
    printf("[BLE-MS] 按复位键重来；先查 PB0=1 选蓝牙 / PE8 复位 / USART2 接线 / 模块是否为 RC6621A\r\n");
}

/**
  * 函    数：从透传收到的字节里识别 "+LED1 ON" / "+LED1 OFF" 并控制本板 LED1
  * 参    数：data / len 是 Ble_Task 一次读到的原始字节（可能分片、粘包）
  * 返 回 值：无
  */
static void ble_ms_rx(const uint8_t *data, uint16_t len)
{
    uint16_t i;

    for (i = 0U; i < len; i++)
    {
        if (s_ble_ms_rxlen < (uint8_t)(BLE_MS_RX_BUF - 1U))
        {
            s_ble_ms_rx[s_ble_ms_rxlen++] = (char)data[i];
        }
        else
        {
            /* 缓冲满还没匹配到：丢掉最老字节，继续滑窗找 */
            memmove(s_ble_ms_rx, s_ble_ms_rx + 1, BLE_MS_RX_BUF - 2U);
            s_ble_ms_rxlen = (uint8_t)(BLE_MS_RX_BUF - 1U);
            s_ble_ms_rx[s_ble_ms_rxlen - 1U] = (char)data[i];
        }
        s_ble_ms_rx[s_ble_ms_rxlen] = '\0';

        if (strstr(s_ble_ms_rx, "+LED1 ON") != NULL)
        {
            Board_GPIO_WritePin(LED1, true);
            printf("[BLE-MS] rx +LED1 ON -> LED1 ON\r\n");
            s_ble_ms_rxlen = 0U;
            s_ble_ms_rx[0] = '\0';
        }
        else if (strstr(s_ble_ms_rx, "+LED1 OFF") != NULL)
        {
            Board_GPIO_WritePin(LED1, false);
            printf("[BLE-MS] rx +LED1 OFF -> LED1 OFF\r\n");
            s_ble_ms_rxlen = 0U;
            s_ble_ms_rx[0] = '\0';
        }
    }
}

/**
  * 函    数：推进蓝牙主从备用演示状态机（Role_Task 每圈调用，不阻塞）
  */
static void ble_ms_task(void)
{
    switch (s_ble_ms_stage)
    {
    case BLE_MS_STAGE_CONFIG:
        if (s_ble_ms_waiting != 0U)
        {
            if (Ble_Ready())
            {
                s_ble_ms_waiting = 0U;
                if ((Ble_LastReply() != NULL) && (strstr(Ble_LastReply(), "OK") != NULL))
                {
                    s_ble_ms_try = 0U;
                    s_ble_ms_idx++;
                    if (s_ble_ms_idx >= BLE_MS_CFG_COUNT)
                    {
                        /* 配置发完：像官方 BLE_Restart() 那样复位模块，让名称/MAC/广告参数生效 */
                        printf("[BLE-MS] config OK -> reset module\r\n");
                        Board_ModuleReset(BOARD_MODULE_BLE);   /* 高 500ms 脉冲；阻塞 0.5s < 1s 狗 */
                        Board_Watchdog_Feed();
                        Ble_Init();                          /* 驱动重新 boot(3s) -> wake -> ready */
                        s_ble_ms_stage = BLE_MS_STAGE_REBOOT;
                        Timer_Reset(&s_ble_ms_t);
                    }
                }
                else
                {
                    s_ble_ms_try++;
                    if (s_ble_ms_try >= BLE_MS_TRY_MAX)
                    {
                        ble_ms_fail("config");
                    }
                }
            }
            else if (Timer_Timeout(&s_ble_ms_t, BLE_MS_AT_TIMEOUT_MS))
            {
                ble_ms_fail("config-timeout");
            }
        }
        else if (Ble_Ready())
        {
            if (Ble_AtCmd(s_ble_ms_cfg_cmds[s_ble_ms_idx]) == 0)
            {
                s_ble_ms_waiting = 1U;
                Timer_Reset(&s_ble_ms_t);
            }
        }
        break;

    case BLE_MS_STAGE_REBOOT:
        if (Ble_Ready())
        {
#if APP_ROLE_GATEWAY
            s_ble_ms_stage = BLE_MS_STAGE_SCAN;   /* 主机：接下来扫描 + 连接 */
#else
            s_ble_ms_stage = BLE_MS_STAGE_DONE;   /* 从机：广播已开，等主机来连 */
            printf("[BLE-MS] slave ready (advertising), waiting for master...\r\n");
#endif
            s_ble_ms_try = 0U;
            s_ble_ms_waiting = 0U;
        }
        else if (Timer_Timeout(&s_ble_ms_t, BLE_MS_REBOOT_TIMEOUT_MS))
        {
            ble_ms_fail("reboot");
        }
        break;

    case BLE_MS_STAGE_SCAN:
        if (s_ble_ms_waiting != 0U)
        {
            if (Ble_Ready())
            {
                s_ble_ms_waiting = 0U;
                if ((Ble_LastReply() != NULL) && (strstr(Ble_LastReply(), "OK") != NULL))
                {
                    s_ble_ms_try = 0U;
                    s_ble_ms_stage = BLE_MS_STAGE_SCAN_WAIT;
                    Timer_Reset(&s_ble_ms_t);
                }
                else
                {
                    s_ble_ms_try++;
                    if (s_ble_ms_try >= BLE_MS_TRY_MAX)
                    {
                        ble_ms_fail("scan");
                    }
                }
            }
            else if (Timer_Timeout(&s_ble_ms_t, BLE_MS_AT_TIMEOUT_MS))
            {
                ble_ms_fail("scan-timeout");
            }
        }
        else if (Ble_Ready())
        {
            if (Ble_AtCmd("AT+SCAN=1,10") == 0)
            {
                s_ble_ms_waiting = 1U;
                Timer_Reset(&s_ble_ms_t);
            }
        }
        break;

    case BLE_MS_STAGE_SCAN_WAIT:
        if (Timer_Timeout(&s_ble_ms_t, BLE_MS_SCAN_WAIT_MS))
        {
            s_ble_ms_stage = BLE_MS_STAGE_CONNECT;
            s_ble_ms_try = 0U;
            s_ble_ms_waiting = 0U;
        }
        break;

    case BLE_MS_STAGE_CONNECT:
        if (s_ble_ms_waiting != 0U)
        {
            if (Ble_Ready())
            {
                s_ble_ms_waiting = 0U;
                if ((Ble_LastReply() != NULL) && (strstr(Ble_LastReply(), "OK") != NULL))
                {
                    s_ble_ms_stage = BLE_MS_STAGE_DONE;
                    printf("[BLE-MS] master connected (AT+CONNECT OK), ready\r\n");
                }
                else
                {
                    s_ble_ms_try++;
                    if (s_ble_ms_try >= BLE_MS_TRY_MAX)
                    {
                        ble_ms_fail("connect");
                    }
                }
            }
            else if (Timer_Timeout(&s_ble_ms_t, BLE_MS_AT_TIMEOUT_MS))
            {
                ble_ms_fail("connect-timeout");
            }
        }
        else if (Ble_Ready())
        {
            if (Ble_AtCmd("AT+CONNECT=,A9:1B:38:9F:49:3D") == 0)
            {
                s_ble_ms_waiting = 1U;
                Timer_Reset(&s_ble_ms_t);
            }
        }
        break;

    case BLE_MS_STAGE_DONE:
        if (Ble_Ready())
        {
            if (Key_Check(KEY_1, KEY_DOWN) != 0U)
            {
                if (Ble_Send((const uint8_t *)"+LED1 ON", 8U))
                {
                    printf("[BLE-MS] tx +LED1 ON\r\n");
                }
                else
                {
                    printf("[BLE-MS] tx +LED1 ON failed\r\n");
                }
            }
            if (Key_Check(KEY_2, KEY_DOWN) != 0U)
            {
                if (Ble_Send((const uint8_t *)"+LED1 OFF", 9U))
                {
                    printf("[BLE-MS] tx +LED1 OFF\r\n");
                }
                else
                {
                    printf("[BLE-MS] tx +LED1 OFF failed\r\n");
                }
            }
        }
        break;

    case BLE_MS_STAGE_FAIL:
    default:
        break;
    }
}

/**
  * 函    数：进入蓝牙主从备用演示（Role_Init 里的唯一动作）
  * 说    明：GATEWAY=主机（扫描并连接）；NODE1/NODE2=从机（开广播等主机）。
  *           不初始化 LoRa/Modbus/4G/WiFi 等业务，只等 RadioLink 把 BLE 驱动带到 ready。
  */
static void ble_ms_init(void)
{
    s_ble_ms_stage = BLE_MS_STAGE_CONFIG;
    s_ble_ms_idx = 0U;
    s_ble_ms_try = 0U;
    s_ble_ms_waiting = 0U;
    s_ble_ms_rxlen = 0U;
    s_ble_ms_rx[0] = '\0';
    Timer_Reset(&s_ble_ms_t);

    Board_GPIO_WritePin(LED1, false);    /* LED1 交给对端命令控制，不做心跳 */
    Ble_SetRxHandler(ble_ms_rx);

#if APP_ROLE_GATEWAY
    printf("[BLE-MS] mode=MASTER (GATEWAY role); peer MAC A9:1B:38:9F:49:3D\r\n");
#else
    printf("[BLE-MS] mode=SLAVE (node role); MAC A9:1B:38:9F:49:3D\r\n");
#endif
    printf("[BLE-MS] linked 后：KEY1 -> +LED1 ON, KEY2 -> +LED1 OFF\r\n");
}

#endif /* LINK_USE_BLE */

/* ==================== 采集节点 NODE1 ==================== */

#if APP_ROLE_NODE1

static uint32_t s_node1_report_ms;      /* 上次上报时刻 */
static uint32_t s_node1_ok;             /* 成功上报次数 */
static char     s_node1_json[LORA_JSON_MAX];
static char     s_node1_out[LORA_JSON_MAX];   /* 追加配置字段后的上报帧 */

/* 温湿度取 ModuleBus(Modbus 从站 1)，光照/烟雾直接取 ADC 本地通道 */
static void node1_report(void)
{
    const sensor_data_t *d = Sensor_Data();
    char temp[8];
    char hum[8];
    uint16_t n;
    uint32_t lux;
    uint16_t smoke;
    bool have_air;

    /* 温湿度没读到过就发 "--"：官方也是没数据就上报默认值，平台只做展示 */
    have_air = (d != NULL) && ((d->valid_mask & SENSOR_VALID_AIR) != 0U);
    if (have_air)
    {
        /* 不用 "%.1f"：不依赖浮点 printf，避免平台 JSON 缺字段 */
        Board_FmtFixed1(temp, (uint16_t)sizeof(temp), d->temp_c);
        Board_FmtFixed1(hum, (uint16_t)sizeof(hum), d->humi_pct);
    }
    else
    {
        (void)snprintf(temp, sizeof(temp), "%s", "--");
        (void)snprintf(hum, sizeof(hum), "%s", "--");
    }

    lux = Adc_Sensor_Lux();
    smoke = Adc_Sensor_SmokePpm();

    n = Json_BuildSensor(temp, hum, lux, smoke, s_node1_json, sizeof(s_node1_json));
    if (n == 0U)
    {
        printf("[ROLE] NODE1 build json fail\r\n");
        return;
    }

#if NODE_RPT_ENABLED
    /* 追加配置字段（如蜂鸣器真实状态），失败时回退到基础帧 */
    n = NodeReport_Build(s_node1_json, NODE_RPT_NODE_N1, s_node1_out, sizeof(s_node1_out));
    if (n == 0U)
    {
        (void)snprintf(s_node1_out, sizeof(s_node1_out), "%s", s_node1_json);
    }
#else
    (void)snprintf(s_node1_out, sizeof(s_node1_out), "%s", s_node1_json);
#endif

    if (role_uplink(s_node1_out))
    {
        s_node1_ok++;
    }
    else
    {
        printf("[ROLE] NODE1 tx busy, next\r\n");
    }
}

/**
  * 函    数：NODE1 收到 LoRa/ZigBee JSON 的处理入口
  * 参    数：json 收到的一帧文本；len 字节数
  * 返 回 值：无
 * 注    意：2026-12-17 起支持自定义格式的蜂鸣器命令；只执行 target=n1 或 all 的命令。
 */
void Role_OnLoRaRx(const char *json, uint16_t len)
{
    json_cmd_t cmd;

    if ((json == NULL) || (len == 0U))
    {
        return;
    }

    if (Json_ParseCommand(json, &cmd))
    {
        const char *target = (cmd.target[0] != '\0') ? cmd.target
                                                      : DlCustom_DefaultTarget(cmd.cmd);
        const dl_cmd_desc_t *desc = DlCustom_Find(cmd.cmd);

        if ((DL_CMD_BUZZER[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_BUZZER) == 0))
        {
            if ((strcmp(target, "n1") == 0) || (strcmp(target, "all") == 0))
            {
                printf("[ROLE] NODE1 rx buzzer value=%s\r\n", cmd.value);
                role_buzzer_apply(cmd.value);
            }
            else
            {
                printf("[ROLE] NODE1 rx buzzer target=%s ignore\r\n",
                       (target[0] != '\0') ? target : "(none)");
            }
            return;
        }
        if ((desc != NULL) && (desc->handler != NULL))
        {
            /* 手写 handler 的命令：只执行发给 NODE1（或 all）的 */
            if ((strcmp(target, "n1") == 0) || (strcmp(target, "all") == 0))
            {
                printf("[ROLE] NODE1 rx custom cmd=%s value=%s\r\n", cmd.cmd, cmd.value);
                if (!DlCustom_Dispatch(&cmd, json))
                {
                    printf("[ROLE] NODE1 custom %s handler failed\r\n", cmd.cmd);
                }
            }
            else
            {
                printf("[ROLE] NODE1 rx custom cmd=%s target=%s ignore\r\n", cmd.cmd, target);
            }
            return;
        }
        return;                 /* 其它内置命令不归 NODE1，安静忽略 */
    }

    /* 非 cmd 对象：可能是别家周期上报的 JSON，静默忽略，避免刷屏。 */
}

/**
  * 函    数：把 ZigBee 收到的一帧原始字节转成字符串后交给同一套下行处理
  * 参    数：data 原始负载；len 字节数
  * 返 回 值：无
  * 注    意：与 NODE2 的 node2_zigbee_rx 相同做法；含 0x00 或超过 ZigBee 帧长直接丢。
  */
static void node1_zigbee_rx(const uint8_t *data, uint16_t len)
{
    char buf[ZIGBEE_USER_MAX + 1U];
    uint16_t i;

    if ((data == NULL) || (len == 0U) || (len > ZIGBEE_USER_MAX))
    {
        return;
    }
    for (i = 0U; i < len; i++)
    {
        if (data[i] == 0U)
        {
            return;
        }
        buf[i] = (char)data[i];
    }
    buf[len] = '\0';
    Role_OnLoRaRx(buf, len);
}

/**
  * 函    数：NODE1 的 MQTT 下行占位回调（采集节点不发 4G，永远不会被调用）
  */
void Role_OnMqttDownlink(const char *json)
{
    (void)json;
}

/**
  * 函    数：NODE1 的 ADC 按键占位回调（PC2 是 ADC 按键；采集节点不使用按钮）
  */
void Role_OnAdcKey(uint8_t key_code)
{
    (void)key_code;
}

/**
  * 函    数：初始化 NODE1 采集节点业务
  * 参    数：无
  * 返 回 值：无
  * 注    意：启动本地 ADC 采样、RS485/Modbus 主站和 LoRa 收包回调；
  *           由 main() 在 RadioLink_Init() 之后调用，必须保证 UART/ADC 已硬件初始化。
  */
void Role_Init(void)
{
#if LINK_USE_BLE
    ble_ms_init();              /* 蓝牙主从备用演示：不启动 LoRa/Modbus 等正式业务 */
#else
    printf("[ROLE] init NODE1 (采集节点)\r\n");
    Adc_Sensor_Init();          /* ADC1 三通道 DMA 连续扫描 + 校准 */
    Rs485Bus_Init();            /* UART5 总线仲裁：必须先于任何 RS485 使用者 */
    (void)Modbus_Init();        /* RS485 主站（内部经 rs485_bus 仲裁） */
    Sensor_Init();              /* 注册温湿度/继电器等从站 */

    LoRa_Init();                /* LoRa255 配置 + JSON 透传 */
    LoRa_SetRxHandler(Role_OnLoRaRx);
    RadioLink_SetRxHandler(RL_MOD_ZIGBEE, node1_zigbee_rx);   /* ZigBee 下的蜂鸣器下行也走同一套解析 */

    printf("[ROLE] NODE1 report=%ums\r\n", (unsigned)ROLE_NODE_REPORT_MS);
#endif
}

/**
  * 函    数：NODE1 采集节点周期任务（主循环每圈调用，全部非阻塞）
  * 参    数：无
  * 返 回 值：无
  * 注    意：顺序执行 ADC 采样 -> Modbus 轮询 -> 传感器缓存 -> LoRa 任务；
  *           每隔 ROLE_NODE_REPORT_MS（默认 5s）打包温湿度/光照/烟雾并上报。
  */
void Role_Task(void)
{
#if LINK_USE_BLE
    ble_ms_task();
#else
    Adc_Sensor_Task();          /* 20ms 采样 → lux / ppm */
    Modbus_Poll();              /* RS485 主站状态机（非阻塞） */
    Sensor_Task();              /* 从站周期轮询 + 继电器 DI/DO 缓存 */

    /* USART3 被 ZigBee 抢走时 LoRa_Task 必须停：否则两个解析器吃同一串口缓冲 */
    if (RadioLink_Active(RL_MOD_LORA))
    {
        LoRa_Task();            /* 配置帧下发 / 收帧 / 发送队列 */
    }

    if (Timer_Expired(&s_node1_report_ms, ROLE_NODE_REPORT_MS))
    {
        node1_report();
    }
#endif
}

/**
  * 函    数：打印 NODE1 的当前状态（role 命令使用）
  */
void Role_Print(void)
{
    const sensor_data_t *d = Sensor_Data();

    printf("[ROLE] %s lora=%s modbus_dev=%u tx_ok=%lu\r\n",
           Role_Name(), LoRa_StateStr(), (unsigned)MB_DEV_MAX,
           (unsigned long)s_node1_ok);
    printf("[ROLE] adc lux=%lu smoke=%uppm raw=%u/%u/%u mv=%u/%u/%u\r\n",
           (unsigned long)Adc_Sensor_Lux(), (unsigned)Adc_Sensor_SmokePpm(),
           (unsigned)Adc_Sensor_Raw(ADC_IDX_LUX),
           (unsigned)Adc_Sensor_Raw(ADC_IDX_SMOKE),
           (unsigned)Adc_Sensor_Raw(ADC_IDX_KEY),
           (unsigned)Adc_Sensor_Mv(ADC_IDX_LUX),
           (unsigned)Adc_Sensor_Mv(ADC_IDX_SMOKE),
           (unsigned)Adc_Sensor_Mv(ADC_IDX_KEY));
    if (d != NULL)
    {
        char t[12];
        char h[12];

        Board_FmtFixed1(t, (uint16_t)sizeof(t), d->temp_c);
        Board_FmtFixed1(h, (uint16_t)sizeof(h), d->humi_pct);
        printf("[ROLE] sensor valid=0x%02X temp=%s hum=%s relayDI=0x%X relayDO=0x%X\r\n",
               (unsigned)d->valid_mask, t, h,
               (unsigned)Sensor_RelayDI(), (unsigned)Sensor_RelayDO());
    }
    printf("[ROLE] json(last)=%s\r\n", s_node1_json[0] ? s_node1_json : "(none)");
}

/**
  * 函    数：NODE1 纯算法自检（JSON/ADC 换算/传感器解析/LoRa 配置）
  * 返 回 值：0 = 全部 PASS；非 0 = 第一个失败项编号
  */
int Role_SelfTest(void)
{
    int r;
    int failed = 0;

    printf("[ROLE] selftest NODE1\r\n");

    r = Json_SelfTest();
    printf("[ROLE]   json_util   %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 1; }

    r = Adc_Sensor_SelfTest();
    printf("[ROLE]   adc_sensor  %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 2; }

    r = Modbus_SelfTest();
    printf("[ROLE]   modbus      %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 3; }

    r = Sensor_SelfTest();
    printf("[ROLE]   sensor      %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 4; }

    r = LoRa_SelfTest();
    printf("[ROLE]   lora        %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 5; }

    printf("[ROLE] selftest %s\r\n", (failed == 0) ? "ALL PASS" : "HAS FAIL");
    return failed;
}

/* ==================== 电机节点 NODE2 ==================== */

#elif APP_ROLE_NODE2

static uint32_t s_node2_report_ms;
/* 上电状态与官方一致是 HOME（node/main.c:80）；若初值给 FAULT，
   第一圈主循环就会先往平台报一次 "2 急停"。 */
static motor_stat_t s_node2_last_stat = MOTOR_STAT_HOME;
static char s_node2_json[LORA_JSON_MAX];

/**
  * 函    数：把电机当前状态组成 {"motor":"x"} 并交给当前 LoRa/ZigBee 链路
  * 参    数：stat 电机状态枚举（HOME/LEFT/RIGHT/FAULT 等）
  * 返 回 值：无
  */
static void node2_report(motor_stat_t stat)
{
    uint16_t n;
    char val[8];
    static char out[LORA_JSON_MAX];

    (void)snprintf(val, sizeof(val), "%d", (int)stat);
    n = Json_BuildMotor(val, s_node2_json, sizeof(s_node2_json));
    if (n == 0U)
    {
        return;
    }
#if NODE_RPT_ENABLED
    n = NodeReport_Build(s_node2_json, NODE_RPT_NODE_N2, out, sizeof(out));
    if (n == 0U)
    {
        (void)snprintf(out, sizeof(out), "%s", s_node2_json);
    }
#else
    (void)snprintf(out, sizeof(out), "%s", s_node2_json);
#endif
    (void)role_uplink(out);
}

/**
  * 函    数：NODE2 的 PC2 ADC 按键处理
  * 参    数：key_code 已消抖的方向键（ADC_KEY_UP/DOWN/LEFT/RIGHT）
  * 返 回 值：无
  * 注    意：UP=机械回零，DOWN=急停，LEFT/RIGHT=移动到左右绝对位置。
  */
void Role_OnAdcKey(uint8_t key_code)
{
    switch ((adc_key_t)key_code)
    {
    case ADC_KEY_UP:    /* 机械回零 */
        printf("[ROLE] NODE2 key UP -> Home\r\n");
        (void)ServoMotor_Home();
        break;
    case ADC_KEY_DOWN:  /* 急停 */
        printf("[ROLE] NODE2 key DOWN -> Stop\r\n");
        (void)ServoMotor_Stop();
        break;
    case ADC_KEY_LEFT:  /* 绝对位置左端 */
        printf("[ROLE] NODE2 key LEFT -> pos %ld\r\n", (long)MOTOR_POS_LEFT);
        (void)ServoMotor_MoveAbs(MOTOR_POS_LEFT);
        break;
    case ADC_KEY_RIGHT: /* 绝对位置右端 */
        printf("[ROLE] NODE2 key RIGHT -> pos %ld\r\n", (long)MOTOR_POS_RIGHT);
        (void)ServoMotor_MoveAbs(MOTOR_POS_RIGHT);
        break;
    default:
        break;
    }
}

/**
  * 函    数：NODE2 收到 LoRa/ZigBee 下行命令的处理入口
  * 参    数：json 文本帧；len 字节数
  * 返 回 值：无
  * 注    意：识别 motor（0/-1/1/2）和 buzzer（0/1）；motor 缺 target 视为旧格式仍认，
  *           buzzer 必须 target=n2 或 all 才执行。
  */
void Role_OnLoRaRx(const char *json, uint16_t len)
{
    json_cmd_t cmd;
    char value[JSON_VAL_MAX];

    if ((json == NULL) || (len == 0U))
    {
        return;
    }

    /* 自定义格式：{"cmd":"motor|buzzer","value":"x","target":"n2|all|..."} */
    if (Json_ParseCommand(json, &cmd))
    {
        const char *target = (cmd.target[0] != '\0') ? cmd.target
                                                      : DlCustom_DefaultTarget(cmd.cmd);
        const dl_cmd_desc_t *desc = DlCustom_Find(cmd.cmd);

        if ((DL_CMD_MOTOR[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_MOTOR) == 0))
        {
            if ((cmd.target[0] == '\0') || (strcmp(target, "n2") == 0) ||
                (strcmp(target, "all") == 0))
            {
                printf("[ROLE] NODE2 rx motor value=%s\r\n", cmd.value);
                (void)ServoMotor_HandleValue(cmd.value);
            }
            else
            {
                printf("[ROLE] NODE2 rx motor target=%s ignore\r\n", target);
            }
            return;
        }
        if ((DL_CMD_BUZZER[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_BUZZER) == 0))
        {
            if ((strcmp(target, "n2") == 0) || (strcmp(target, "all") == 0))
            {
                printf("[ROLE] NODE2 rx buzzer value=%s\r\n", cmd.value);
                role_buzzer_apply(cmd.value);
            }
            else
            {
                printf("[ROLE] NODE2 rx buzzer target=%s ignore\r\n",
                       (target[0] != '\0') ? target : "(none)");
            }
            return;
        }
        if ((desc != NULL) && (desc->handler != NULL))
        {
            /* 手写 handler 的命令：只执行发给 NODE2（或 all）的 */
            if ((strcmp(target, "n2") == 0) || (strcmp(target, "all") == 0))
            {
                printf("[ROLE] NODE2 rx custom cmd=%s value=%s\r\n", cmd.cmd, cmd.value);
                if (!DlCustom_Dispatch(&cmd, json))
                {
                    printf("[ROLE] NODE2 custom %s handler failed\r\n", cmd.cmd);
                }
            }
            else
            {
                printf("[ROLE] NODE2 rx custom cmd=%s target=%s ignore\r\n", cmd.cmd, target);
            }
            return;
        }
        return;                 /* led/com0 等内置命令不归 NODE2 */
    }

    /* 网关发来 {"cmd":"motor","value":"1"}，交给电机模块解析 "0"/"1"/"2"/"3" */
    if (Json_ParseMotorCmd(json, value, sizeof(value)))
    {
        printf("[ROLE] NODE2 rx motor value=%s\r\n", value);
        (void)ServoMotor_HandleValue(value);
        return;
    }

    printf("[ROLE] NODE2 rx ignore: %.*s\r\n", (int)len, json);
}

/**
  * 函    数：把 ZigBee 收到的一帧原始字节转成 JSON 字符串后交给电机命令解析
  * 参    数：data 原始负载；len 字节数
  * 返 回 值：无
  * 注    意：ZigBee 回调给的是 (uint8_t *, len)，不像 LoRa 回调直接给字符串；
  *           这里补成 0 结尾的缓冲后复用 Role_OnLoRaRx() 的解析，
  *           含 0x00 或超过 ZIGBEE_USER_MAX 的帧直接丢弃。
  */
static void node2_zigbee_rx(const uint8_t *data, uint16_t len)
{
    char buf[ZIGBEE_USER_MAX + 1U];
    uint16_t i;

    if ((data == NULL) || (len == 0U) || (len > ZIGBEE_USER_MAX))
    {
        return;
    }
    for (i = 0U; i < len; i++)
    {
        if (data[i] == 0U)
        {
            return;
        }
        buf[i] = (char)data[i];
    }
    buf[len] = '\0';
    Role_OnLoRaRx(buf, len);
}

/**
  * 函    数：NODE2 的 MQTT 下行占位回调（电机节点不直接连 4G）
  */
void Role_OnMqttDownlink(const char *json)
{
    (void)json;
}

/**
  * 函    数：初始化 NODE2 电机节点业务
  * 参    数：无
  * 返 回 值：无
  * 注    意：初始化 ADC 按键和 RS485 电机驱动，按官方顺序把“设置模式、回零方向/速度、
  *           原点参数、机械回零”四条命令入队（非阻塞等待执行）。
  */
void Role_Init(void)
{
#if LINK_USE_BLE
    ble_ms_init();              /* 蓝牙主从备用演示：不启动电机/Modbus 等正式业务 */
#else
    printf("[ROLE] init NODE2 (电机节点)\r\n");
    AdcKey_Init();              /* PC2 ADC 矩阵按键，50ms 复采 */
    Rs485Bus_Init();            /* UART5 总线仲裁：电机独占前必须先初始化 */
    ServoMotor_Init();          /* 0xFA 私有协议，经 rs485_bus 仲裁 */

    /* 官方节点上电序列（exp13-节点 main.c:66-84），原样照抄：
         0x82 模式 0x05（UART 总线模式）→ 0x90 回零方向0/速度100
         → 0x94 原点偏移 0xC640、模式 1、电流 0x0258 → 0x91 机械回零
       官方中间 delay_ms(150)；我们靠队列 + MOTOR_CMD_GAP_MS 节流，不阻塞。
       队列深度 4，正好塞满这 4 条，顺序执行。 */
    if (!ServoMotor_SetMode(0x05U))
    {
        printf("[ROLE] NODE2 queue full at SetMode\r\n");
    }
    if (!ServoMotor_HomeDirSpeed(0x00U, 0x0064U))
    {
        printf("[ROLE] NODE2 queue full at HomeDirSpeed\r\n");
    }
    if (!ServoMotor_HomeParam((int32_t)0xC640, 0x01U, 0x0258U))
    {
        printf("[ROLE] NODE2 queue full at HomeParam\r\n");
    }
    if (!ServoMotor_Home())
    {
        printf("[ROLE] NODE2 queue full at Home\r\n");
    }
    printf("[ROLE] NODE2 motor init: mode=05 home(dir0,sp100) origin=0xC640 then Home\r\n");

    LoRa_Init();
    LoRa_SetRxHandler(Role_OnLoRaRx);
    /* ZigBee 模式下网关转发的电机命令也走同一套解析（2026-12-15 补缺）。 */
    RadioLink_SetRxHandler(RL_MOD_ZIGBEE, node2_zigbee_rx);

    printf("[ROLE] NODE2 report=%ums\r\n", (unsigned)ROLE_MOTOR_REPORT_MS);
#endif
}

/**
  * 函    数：NODE2 电机节点周期任务（主循环每圈调用）
  * 参    数：无
  * 返 回 值：无
  * 注    意：处理 ADC 按键事件、推进电机命令队列和 LoRa 收发；
  *           电机状态发生变化立即回报，否则每 ROLE_MOTOR_REPORT_MS 兜底重报。
  */
void Role_Task(void)
{
    uint8_t key;
    motor_stat_t stat;

#if LINK_USE_BLE
    ble_ms_task();
#else
    AdcKey_Task();
    key = (uint8_t)AdcKey_Get();      /* Get 会把事件取走，按住只报一次 */
    if (key != (uint8_t)ADC_KEY_NONE)
    {
        Role_OnAdcKey(key);
    }

    Rs485Bus_Poll();            /* 逐字节搬 UART5 → 判帧（电机应答靠它） */
    ServoMotor_Task();

    /* 串口槽位被抢走时让出：ZigBee 模式下 LoRa_Task 必须停 */
    if (RadioLink_Active(RL_MOD_LORA))
    {
        LoRa_Task();
    }

    /* 状态变化立刻回报；另外每 5s 兜底重报一次，防网关丢帧后状态不同步 */
    stat = ServoMotor_Status();
    if ((stat != s_node2_last_stat) ||
        Timer_Expired(&s_node2_report_ms, ROLE_MOTOR_REPORT_MS))
    {
        if (stat != s_node2_last_stat)
        {
            s_node2_last_stat = stat;
            printf("[ROLE] NODE2 status %s\r\n", ServoMotor_StatusStr());
        }
        node2_report(stat);
    }
#endif
}

/**
  * 函    数：打印 NODE2 的电机/链路/按键状态（role 命令使用）
  */
void Role_Print(void)
{
    uint32_t tx, ack, err;

    ServoMotor_Stats(&tx, &ack, &err);
    printf("[ROLE] %s lora=%s motor=%s pos=%ld busy=%u\r\n",
           Role_Name(), LoRa_StateStr(), ServoMotor_StatusStr(),
           (long)ServoMotor_Position(), (unsigned)ServoMotor_Busy());
    printf("[ROLE] motor frame tx=%lu ack=%lu err=%lu key=%s\r\n",
           (unsigned long)tx, (unsigned long)ack, (unsigned long)err,
           AdcKey_Str(AdcKey_Peek()));
    printf("[ROLE] json(last)=%s\r\n", s_node2_json[0] ? s_node2_json : "(none)");
}

/**
  * 函    数：NODE2 纯算法自检（JSON 解析、电机协议帧、LoRa 配置）
  * 返 回 值：0 = 全部 PASS；非 0 = 第一个失败项编号
  */
int Role_SelfTest(void)
{
    int r;
    int failed = 0;

    printf("[ROLE] selftest NODE2\r\n");

    r = Json_SelfTest();
    printf("[ROLE]   json_util   %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 1; }

    r = ServoMotor_SelfTest();
    printf("[ROLE]   servo_motor %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 2; }

    r = LoRa_SelfTest();
    printf("[ROLE]   lora        %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 3; }

    printf("[ROLE] selftest %s\r\n", (failed == 0) ? "ALL PASS" : "HAS FAIL");
    return failed;
}

/* ==================== 网关 GATEWAY ==================== */

#else

/* 网关缓存最近一帧节点数据：NODE1 一条、NODE2 一条，最多两条一起发 */
#define GW_NODE_SLOT_MAX    2U
#define GW_SLOT_NODE1       0U
#define GW_SLOT_NODE2       1U
#define GW_ITEM_MAX         JSON_BUF_SMALL

static char     s_gw_node[GW_NODE_SLOT_MAX][GW_ITEM_MAX];
static bool     s_gw_node_used[GW_NODE_SLOT_MAX];
static bool     s_gw_dirty;
static uint32_t s_gw_pub_ms;
static uint32_t s_gw_pub_ok;
static uint32_t s_gw_pub_err;

/**
  * 函    数：把收到的节点 JSON 放进网关缓存槽（每路节点只保留最新一帧）
  * 参    数：json 节点上报的原始 JSON 字符串（NUL 结尾）
  * 返 回 值：无
  * 注    意：按字段区分节点：含 "motor" 的进 NODE2 槽，其余进 NODE1 槽；
  *           每次都覆盖该节点自己的槽，不保留历史帧。即使内容相同也置 dirty，
  *           因为每一帧都是节点心跳，网页要靠新 MQTT 报文判断设备在线。
  *           这里不做 JSON 合法性校验，调用方保证传入的是完整文本帧。
  */
static void gw_store(const char *json)
{
    uint8_t slot = (strstr(json, "\"motor\"") != NULL) ? GW_SLOT_NODE2 : GW_SLOT_NODE1;

    (void)snprintf(s_gw_node[slot], sizeof(s_gw_node[slot]), "%s", json);
    s_gw_node_used[slot] = true;
    s_gw_dirty = true;
}

/**
  * 函    数：网关当前是否有可用的上云出口（4G / WiFi / NB，编译期选）
  * 参    数：无
  * 返 回 值：true = 可以发布
  * 注    意：有效 WiFi = CLOUD_VIA_WIFI=1 且 BOARD_HAS_WIFI=1。优先级 WiFi → NB(若 LINK_USE_NB=1) → 4G(若 BOARD_HAS_4G=1)。
  *           BOARD_HAS_WIFI=0 / BOARD_HAS_4G=0 是屏蔽开关：被屏蔽的云出口不初始化、不参与判断
  *           （屏蔽 4G 且没选 NB → 这里返回 false，网关只缓存不上云）。
  *           NB 是备用云出口：驱动状态机仍由 RadioLink_Task 推进，这里只查它是否 ready。
  */
static bool role_cloud_ready(void)
{
#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
    return RadioLink_Ready(RL_MOD_WIFI) && MqttTcp_Ready();
#elif LINK_USE_NB
    return RadioLink_Ready(RL_MOD_NB);
#elif BOARD_HAS_4G
    return RadioLink_Active(RL_MOD_4G) && Cell_Ready();
#else
    return false;                   /* WiFi/4G 都被屏蔽且未选 NB：没有云出口 */
#endif
}

/**
  * 函    数：网关“上云”发送出口（4G/WiFi/NB 共用同一份 payload，格式由上层统一为官方数组）
  * 参    数：payload 要发送的 JSON 字符串（NUL 结尾）
  * 返 回 值：true = 已交给驱动/入队；false = 失败或队列满
  * 注    意：NB 走 RadioLink 的统一发送口（内部就是 Nb_Send，要求当前 owner 是 NB 且 ready）。
  */
static bool role_cloud_send(const char *payload)
{
#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
    return MqttTcp_Publish(payload);
#elif LINK_USE_NB
    return RadioLink_Send(RL_MOD_NB, (const uint8_t *)payload, (uint16_t)strlen(payload));
#elif BOARD_HAS_4G
    return Cell_Publish(payload);
#else
    (void)payload;
    return false;                   /* 没有云出口（WiFi/4G 屏蔽且未选 NB） */
#endif
}

/**
  * 函    数：把网关缓存的节点 JSON 组装为平台属性数组并经 4G/MQTT 上报
  * 参    数：无
  * 返 回 值：无
  * 注    意：只在新数据置 dirty 后才上报；没有缓存数据时不上报空数组；
  *           云未就绪或发布队列满时保留 dirty，下一个周期重试；成功入队后清 dirty。
  */
static void gw_publish(void)
{
    const char *items[GW_NODE_SLOT_MAX];
    uint8_t n = 0U;
    uint8_t i;
    char arr[JSON_BUF_GATEWAY];

    if (!s_gw_dirty)
    {
        return;                         /* 没有新帧，不重复发旧缓存 */
    }

    for (i = 0U; i < GW_NODE_SLOT_MAX; i++)
    {
        if (s_gw_node_used[i])
        {
            items[n++] = s_gw_node[i];
        }
    }

    if (n == 0U)
    {
        return;                         /* 还没有节点数据，不上报空数组 */
    }

    /* 组上行 payload：格式由 cloud_payload.c + CLOUD_PAYLOAD_MODE 决定
       （默认官方实验13 属性数组 [{"id":"Temp","value":"25.2"},...]；4G/WiFi 共用）。 */
    if (CloudPayload_BuildUplink(items, n, arr, sizeof(arr)) == 0U)
    {
        printf("[ROLE] GATEWAY build uplink fail\r\n");
        return;
    }

    if (!role_cloud_ready())
    {
#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
        printf("[ROLE] GATEWAY wifi %s, hold %u item(s)\r\n",
               MqttTcp_StateStr(), (unsigned)n);
#elif LINK_USE_NB
        printf("[ROLE] GATEWAY nb %s, hold %u item(s)\r\n",
               Nb_StateStr(), (unsigned)n);
#elif BOARD_HAS_4G
        printf("[ROLE] GATEWAY cell %s, hold %u item(s)\r\n",
               Cell_StateStr(), (unsigned)n);
#else
        printf("[ROLE] GATEWAY no cloud path (WiFi/4G masked, NB off), hold %u item(s)\r\n",
               (unsigned)n);
#endif
        return;
    }

    if (role_cloud_send(arr))
    {
        s_gw_dirty = false;
        s_gw_pub_ok++;
        printf("[ROLE] GATEWAY tx %s\r\n", arr);
    }
    else
    {
        s_gw_pub_err++;
        printf("[ROLE] GATEWAY publish busy, retry next\r\n");
    }
}

/**
  * 函    数：下行执行后把结果状态回传平台，让平台控件状态闭环
  * 参    数：id 属性名（"led" / "com0" 等）；value 实际生效的数值
  * 返 回 值：无
  * 注    意：载荷形如 [{"id":"led","value":"50"}]；4G 未就绪时不入队。
  */
static void gw_report_state(const char *id, unsigned value)
{
    char buf[JSON_BUF_SMALL];

    if (!role_cloud_ready())
    {
        return;
    }
    if (CloudPayload_BuildState(id, value, buf, (uint16_t)sizeof(buf)) == 0U)
    {
        return;
    }
    if (role_cloud_send(buf))
    {
        printf("[ROLE] GATEWAY state %s\r\n", buf);
    }
}

/**
  * 函    数：GATEWAY 收到节点 LoRa JSON 的处理入口
  * 参    数：json 节点上报文本；len 字节数
  * 返 回 值：无
  * 注    意：先存入该节点最新一帧并置 dirty；若云已就绪则立刻发布，未就绪等 5s 兜底任务再发。
  */
void Role_OnLoRaRx(const char *json, uint16_t len)
{
    if ((json == NULL) || (len == 0U))
    {
        return;
    }
    printf("[ROLE] GATEWAY rx %.*s\r\n", (int)len, json);
    gw_store(json);

    /* 每路只保留最新一帧：收到即发当前最新包；5s 定时器只在 dirty（未发成功/
       云未就绪）时重试，不再反复重发旧缓存。 */
    if (role_cloud_ready())
    {
        gw_publish();
    }
}

/**
  * 函    数：执行 led 下行（可调灯 PWM 亮度 0~100）
  * 参    数：value 已校验的亮度字符串
  * 返 回 值：无
  */
static void gw_apply_led(const char *value)
{
    long br = strtol(value, NULL, 10);
    uint8_t pct;

    if (br < 0L)
    {
        br = 0L;
    }
    if (br > 100L)
    {
        br = 100L;
    }
    pct = (uint8_t)br;
    PwmLight_Set(pct);
    printf("[ROLE] GATEWAY downlink led=%u%%\r\n", (unsigned)pct);
    gw_report_state("led", pct);   /* 官方回传执行结果，平台开关状态才闭环 */
}

/**
  * 函    数：执行 com0 下行（RS485 继电器吸合/断开，带失败时读回 DO）
  * 参    数：value "1" 吸合 / "0" 断开
  * 返 回 值：无
  */
static void gw_apply_com0(const char *value)
{
    /* 官方语义：com0 "1" = 吸合（ON），"0" = 断开 */
    bool on = (value[0] == '1');
    bool accepted = Sensor_RelayWrite(0U, on);

    /* 写队列满/RS485 忙时不能上报"意图态"：平台会显示已开关而继电器没动。
       官方例程是"写 → 读回 DO → 报读回值"，这里至少做到失败时报读回值并留日志。 */
    if (!accepted)
    {
        /* Sensor_RelayReadDO() 只是"提交一次读事务"，拿不到电平；缓存值要靠 Sensor_RelayDO() */
        bool actual = Sensor_RelayDO();

        printf("[ROLE] GATEWAY com0=%s write busy, DO still %s\r\n",
               on ? "ON" : "OFF", actual ? "ON" : "OFF");
        gw_report_state("com0", actual ? 1U : 0U);
    }
    else
    {
        printf("[ROLE] GATEWAY downlink com0=%s (relay %s)\r\n",
               value, on ? "ON" : "OFF");
        gw_report_state("com0", on ? 1U : 0U);
    }
}

/**
  * 函    数：把自定义命令经当前 LoRa/ZigBee 链路转发给节点
  * 参    数：cmd_name 命令名；value 值；target gw/n1/n2/all
  * 返 回 值：true = 已交给 driver 入队；false = 组包/发送失败
  */
static bool gw_send_cmd(const char *cmd_name, const char *value, const char *target)
{
    char cmd[64];
    uint16_t n = CloudPayload_BuildCommand(cmd_name, value, target, cmd, (uint16_t)sizeof(cmd));

    /* 走 role_uplink 而不是 LoRa_SendMotorCommand：切到 ZigBee 后也要能转发 */
    if ((n == 0U) || !role_uplink(cmd))
    {
        return false;
    }
    printf("[ROLE] GATEWAY forward cmd=%s value=%s target=%s\r\n", cmd_name, value, target);
    return true;
}

/**
  * 函    数：解析并执行网关下行命令
  * 参    数：json 平台下发的一帧 JSON
  * 返 回 值：无
  * 注    意：支持两套格式：
  *   旧官方数组/扁平对象：[{"id":"led","value":"50"}] / {"led":"50"}（保持兼容）
  *   新自定义对象：{"cmd":"buzzer","value":"1","target":"n2"}
  *     target: gw/n1/n2/all，缺省 gw；led/com0 只给 gw（all 也可），motor 给 n2/all；
  *     buzzer 给 gw（网关自己）、n1/n2/all（经 LoRa 广播，节点按 target 过滤）。
  *   led 是 0~100 亮度（不是开关）；com0 1=吸合；motor 不本地执行。
  */
static void Role_ApplyDownlink(const char *json)
{
    json_cmd_t cmd;
    char led[JSON_VAL_MAX];
    char com0[JSON_VAL_MAX];
    char motor[JSON_VAL_MAX];
    bool any;

    if (json == NULL)
    {
        return;
    }

    /* ===== 新自定义命令格式：{"cmd":"...","value":"...","target":"..."} ===== */
    if (CloudPayload_ParseCommand(json, &cmd))
    {
        const char *target = (cmd.target[0] != '\0') ? cmd.target
                                                      : DlCustom_DefaultTarget(cmd.cmd);
        const dl_cmd_desc_t *desc;

        if ((DL_CMD_LED[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_LED) == 0))
        {
            if ((strcmp(target, "gw") == 0) || (strcmp(target, "all") == 0))
            {
                gw_apply_led(cmd.value);
            }
            else
            {
                printf("[ROLE] GATEWAY led target=%s unsupported\r\n", target);
            }
            return;
        }

        if ((DL_CMD_COM0[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_COM0) == 0))
        {
            if ((strcmp(target, "gw") == 0) || (strcmp(target, "all") == 0))
            {
                gw_apply_com0(cmd.value);
            }
            else
            {
                printf("[ROLE] GATEWAY com0 target=%s unsupported\r\n", target);
            }
            return;
        }

        if ((DL_CMD_MOTOR[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_MOTOR) == 0))
        {
            if ((strcmp(target, "n2") == 0) || (strcmp(target, "all") == 0))
            {
                if (!gw_send_cmd(cmd.cmd, cmd.value, target))
                {
                    printf("[ROLE] GATEWAY motor fwd busy, drop\r\n");
                }
            }
            else
            {
                printf("[ROLE] GATEWAY motor target=%s unsupported\r\n", target);
            }
            return;
        }

        if ((DL_CMD_BUZZER[0] != '\0') && (strcmp(cmd.cmd, DL_CMD_BUZZER) == 0))
        {
            bool local = (strcmp(target, "gw") == 0) || (strcmp(target, "all") == 0);
            bool remote = (strcmp(target, "n1") == 0) || (strcmp(target, "n2") == 0) ||
                          (strcmp(target, "all") == 0);

            if (local)
            {
                printf("[ROLE] GATEWAY downlink buzzer=%s\r\n", cmd.value);
                role_buzzer_apply(cmd.value);
            }
            if (remote && !gw_send_cmd(cmd.cmd, cmd.value, target))
            {
                printf("[ROLE] GATEWAY buzzer fwd busy, drop\r\n");
            }
            return;
        }

        /* 自定义命令：生成表里有手写 handler 的才执行 */
        desc = DlCustom_Find(cmd.cmd);
        if ((desc != NULL) && (desc->handler != NULL))
        {
            bool local = (strcmp(target, "gw") == 0) || (strcmp(target, "all") == 0);
            bool remote = (strcmp(target, "n1") == 0) || (strcmp(target, "n2") == 0) ||
                          (strcmp(target, "all") == 0);

            if (local)
            {
                printf("[ROLE] GATEWAY downlink custom cmd=%s value=%s\r\n", cmd.cmd, cmd.value);
                if (!DlCustom_Dispatch(&cmd, json))
                {
                    printf("[ROLE] GATEWAY custom %s handler failed\r\n", cmd.cmd);
                }
            }
            if (remote && !gw_send_cmd(cmd.cmd, cmd.value, target))
            {
                printf("[ROLE] GATEWAY %s fwd busy, drop\r\n", cmd.cmd);
            }
            return;
        }

        printf("[ROLE] GATEWAY downlink unknown: %s\r\n", json);
        return;
    }

    /* ===== 旧官方数组 / 扁平对象（保持兼容） ===== */
    led[0] = '\0';
    com0[0] = '\0';
    motor[0] = '\0';

    any = CloudPayload_ParseDownlink(json, led, com0, motor, sizeof(led));
    if (!any)
    {
        printf("[ROLE] GATEWAY downlink unknown: %s\r\n", json);
        return;
    }

    if (led[0] != '\0')
    {
        gw_apply_led(led);
    }

    if (com0[0] != '\0')
    {
        gw_apply_com0(com0);
    }

    if (motor[0] != '\0')
    {
        /* 旧官方 motor 命令仍转发给 NODE2；新格式带 target，老节点忽略多余字段 */
        if (!gw_send_cmd(DL_CMD_MOTOR, motor, "n2"))
        {
            printf("[ROLE] GATEWAY motor fwd busy, drop\r\n");
        }
    }
}

/**
  * 函    数：把回调给的原始负载拷贝为以 NUL 结尾的 C 字符串
  * 参    数：data 原始字节；len 字节数；out 输出缓冲；cap 缓冲容量
  * 返 回 值：true = 合法且拷贝成功；false = 参数非法/含 0x00/缓冲不够
  * 注    意：任何不合法帧都返回 false，调用方直接丢弃，不做半帧处理。
  */
static bool role_rx_copy(const uint8_t *data, uint16_t len, char *out, uint16_t cap)
{
    uint16_t i;

    if ((data == NULL) || (len == 0U) || (cap == 0U))
    {
        return false;
    }
    for (i = 0U; i < len; i++)
    {
        if (data[i] == 0U)
        {
            return false;
        }
        if (i + 1U >= cap)
        {
            return false;
        }
        out[i] = (char)data[i];
    }
    out[i] = '\0';
    return true;
}

/**
  * 函    数：WiFi/BLE/NB 的下行回调入口（与 4G 下行共用同一套执行逻辑）
  * 参    数：data 原始负载；len 字节数
  * 返 回 值：无
  * 注    意：在各自模块的 Task 上下文执行，不是中断上下文；继电器写事务最多阻塞几十毫秒。
  */
static void Role_OnLinkDownlink(const uint8_t *data, uint16_t len)
{
    char buf[JSON_BUF_SMALL];

    if (!role_rx_copy(data, len, buf, (uint16_t)sizeof(buf)))
    {
        printf("[ROLE] GATEWAY downlink drop %u bytes\r\n", (unsigned)len);
        return;
    }
    Role_ApplyDownlink(buf);
}

/**
  * 函    数：ZigBee 上行回调（节点上报传感器 JSON 时与 LoRa 收帧同路处理）
  * 参    数：data 原始负载；len 字节数
  * 返 回 值：无
  * 注    意：只接受首字节是 '{' 的 JSON 文本；先覆盖该节点最新一帧，云就绪时立即发布。
  */
static void Role_OnZigbeeRx(const uint8_t *data, uint16_t len)
{
    char buf[JSON_BUF_SMALL];

    if (!role_rx_copy(data, len, buf, (uint16_t)sizeof(buf)) || (buf[0] != '{'))
    {
        printf("[ROLE] ZIGBEE rx non-json drop %u bytes\r\n", (unsigned)len);
        return;
    }
    printf("[ROLE] ZIGBEE rx %s\r\n", buf);
    gw_store(buf);
    if (role_cloud_ready())
    {
        gw_publish();
    }
}

/**
  * 函    数：GATEWAY 的 MQTT 下行回调入口（转给 Role_ApplyDownlink 执行）
  */
void Role_OnMqttDownlink(const char *json)
{
    Role_ApplyDownlink(json);
}

#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
/**
  * 函    数：WiFi 上云的 MQTT 下行回调（payload 已是完整一帧，补 NUL 后交执行层）
  * 参    数：data 下行 payload；len 字节数
  * 返 回 值：无
  */
static void role_wifi_downlink(const uint8_t *data, uint16_t len)
{
    char buf[JSON_BUF_SMALL];

    if (!role_rx_copy(data, len, buf, (uint16_t)sizeof(buf)))
    {
        printf("[ROLE] GATEWAY wifi downlink drop %u bytes\r\n", (unsigned)len);
        return;
    }
    Role_ApplyDownlink(buf);
}
#endif

/**
  * 函    数：GATEWAY 的 ADC 按键占位回调（网关不处理本地 ADC 按键）
  */
void Role_OnAdcKey(uint8_t key_code)
{
    (void)key_code;
}

/**
  * 函    数：初始化 GATEWAY 网关业务
  * 参    数：无
  * 返 回 值：无
  * 注    意：启动 LoRa、RS485 继电器、4G/MQTT（或 WiFi / NB 备用云出口），并给 WiFi/BLE/NB/ZigBee 挂下行回调。
  */
void Role_Init(void)
{
#if LINK_USE_BLE
    ble_ms_init();              /* 蓝牙主从备用演示（GATEWAY=主机）：不启动正式网关业务 */
#else
    printf("[ROLE] init GATEWAY (网关)\r\n");
    LoRa_Init();                    /* 收节点数据 */
    LoRa_SetRxHandler(Role_OnLoRaRx);

    /* 网关也要跑本地 RS485：平台下发的 com0 要真正写继电器（官方 gw 主循环
       里 DI_DO/继电器是与 4G 并行轮询的，之前只在 EN_4G_LORA_485 分支里初始化，
       那条分支默认关，导致 0x10 帧永远发不出去）。 */
    Rs485Bus_Init();
    Modbus_Init();
    Sensor_Init();

#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
    /* WiFi 上云：ESP-12F 透传承载 MQTT（mqtt_tcp.c），与 4G 同一份官方数组格式/主题 */
    MqttTcp_Init();
    MqttTcp_SetRxHandler(role_wifi_downlink);
#elif LINK_USE_NB
    /* NB-IoT 上云（备用）：LINK_USE_NB=1 时 UART4 的 owner=NB，Nb_Init/Nb_Task 由 RadioLink 负责；
       这里不能调 Cell_Init，否则 4G 状态机会和 NB 抢同一个 UART4。
       下行回调见下面统一的 RadioLink_SetRxHandler(RL_MOD_NB, Role_OnLinkDownlink)。 */
#elif BOARD_HAS_4G
    Cell_Init();                    /* 4G/MQTT（EC600M） */
    Cell_SetDownlink(Role_OnMqttDownlink);
#else
    /* 4G 被 BOARD_HAS_4G=0 屏蔽（且没选 WiFi/NB）：不初始化任何云驱动，网关只做本地/缓存。 */
#endif

    /* 新三路（WiFi/BLE/NB）与 ZigBee 的接收回调必须在这里挂上：
       驱动只用 s_rx_cb 往外递数据，不挂就是"收得到、全丢"。 */
#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
    RadioLink_SetRxHandler(RL_MOD_WIFI, MqttTcp_OnRx);   /* 二进制 MQTT 帧 → MqttTcp 拆包 */
#else
    RadioLink_SetRxHandler(RL_MOD_WIFI, Role_OnLinkDownlink);
#endif
    RadioLink_SetRxHandler(RL_MOD_BLE, Role_OnLinkDownlink);
    RadioLink_SetRxHandler(RL_MOD_NB, Role_OnLinkDownlink);
    RadioLink_SetRxHandler(RL_MOD_ZIGBEE, Role_OnZigbeeRx);

    printf("[ROLE] GATEWAY pub=%ums\r\n", (unsigned)ROLE_GATEWAY_PUB_MS);
#endif
}

/**
  * 函    数：GATEWAY 网关周期任务（主循环每圈调用，全部非阻塞）
  * 参    数：无
  * 返 回 值：无
  * 注    意：轮询 RS485 继电器和 Modbus；按当前 owner 调 LoRa_Task/Cell_Task；
  *           每 ROLE_GATEWAY_PUB_MS 仅在 dirty（未发成功/云未就绪）时重试发布最新数据。
  */
void Role_Task(void)
{
#if LINK_USE_BLE
    ble_ms_task();
#else
    Rs485Bus_Poll();                /* 逐字节搬 UART5 → 判帧 */
    Modbus_Poll();                  /* 继电器 DI/DO 轮询 + 平台写命令 */
    Sensor_Task();                  /* 解析继电器状态、写队列推进 */

    /* 网关两个槽位都可能被换掉（ZigBee / NB），换掉就得让出串口 */
    if (RadioLink_Active(RL_MOD_LORA))
    {
        LoRa_Task();
    }
#if CLOUD_VIA_WIFI && BOARD_HAS_WIFI
    MqttTcp_Task();                 /* MQTT 握手/保活/重连（底层 WiFi 状态机由 RadioLink_Task 推） */
#elif !LINK_USE_NB && BOARD_HAS_4G
    if (RadioLink_Active(RL_MOD_4G))
    {
        Cell_Task();
    }
#else
    /* NB 上云（备用）：Nb_Init/Nb_Task 由 RadioLink_Task 推进（main 主循环里紧跟 Role_Task 调用）；
       4G 被 BOARD_HAS_4G=0 屏蔽时同样不调 Cell_Task（此时 UART4 槽可能空着或给 NB）。 */
#endif

    if (Timer_Expired(&s_gw_pub_ms, ROLE_GATEWAY_PUB_MS))
    {
        gw_publish();
    }
#endif
    /* 网关板载按键：KEY1 单击 → PWM 调光 50%，KEY2 单击 → 关灯（0%） */
    if (Key_Check(KEY_1, KEY_SINGLE) != 0U)
    {
        PwmLight_Set(50);
    }
    if (Key_Check(KEY_2, KEY_SINGLE) != 0U)
    {
        PwmLight_Set(0);
    }
}

/**
  * 函    数：打印 GATEWAY 的链路/发布统计/缓存内容（role 命令使用）
  */
void Role_Print(void)
{
    printf("[ROLE] %s lora=%s cell=%s pub_ok=%lu pub_err=%lu\r\n",
           Role_Name(), LoRa_StateStr(), Cell_StateStr(),
           (unsigned long)s_gw_pub_ok, (unsigned long)s_gw_pub_err);
    printf("[ROLE] gw slot0=%s\r\n", s_gw_node_used[0] ? s_gw_node[0] : "(empty)");
    printf("[ROLE] gw slot1=%s\r\n", s_gw_node_used[1] ? s_gw_node[1] : "(empty)");
#if LINK_USE_NB
    printf("[ROLE] nb=%s\r\n", Nb_StateStr());
#endif
    printf("[ROLE] lora info=%s\r\n", LoRa_Info());
}

/**
  * 函    数：GATEWAY 纯算法自检（JSON 解析/组包、LoRa 配置、EC600M 逻辑）
  * 返 回 值：0 = 全部 PASS；非 0 = 第一个失败项编号
  */
int Role_SelfTest(void)
{
    int r;
    int failed = 0;

    printf("[ROLE] selftest GATEWAY\r\n");

    r = Json_SelfTest();
    printf("[ROLE]   json_util   %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 1; }

    r = LoRa_SelfTest();
    printf("[ROLE]   lora        %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 2; }

    r = Cell_SelfTest();
    printf("[ROLE]   cell        %s (%d)\r\n", (r == 0) ? "PASS" : "FAIL", r);
    if (r != 0) { failed = 3; }

    printf("[ROLE] selftest %s\r\n", (failed == 0) ? "ALL PASS" : "HAS FAIL");
    return failed;
}

#endif /* APP_ROLE_* */
