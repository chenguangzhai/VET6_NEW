/**
  * MQTT 3.1.1 精简客户端（跑在 ESP-12F 透传 TCP 链路之上）
  *
  * ==================== 为什么单独写这一个文件 ====================
  *   正式上云走 4G EC600M 的 AT+QMT* 指令（cell.c/ec600m.c）；测试桥手上只有
  *   ESP-12F WiFi，链路是 STA 透传（CIPMODE=1），TCP 上跑的是**二进制 MQTT 帧**，
  *   不能再走 JSON 分帧器。所以这里实现最小 MQTT 客户端：CONNECT / SUBSCRIBE /
  *   PUBLISH(QoS0) / PINGREQ，解析 CONNACK / SUBACK / PINGRESP / 服务端 PUBLISH，
  *   把下行 payload 原样交给注册的回调（role.c 的 Role_OnLinkDownlink）。
  *
  * ==================== 状态流 ====================
  *   IDLE(等 WiFi ready) → CONNECT(等 CONNACK) → SUBSCRIBE(等 SUBACK)
  *        → READY（周期 PUBLISH / PINGREQ）；任一步超时重试 3 次回 IDLE；
  *        WiFi 掉线或 90s 无服务端报文 → 回 IDLE 重连。
  *
  * ==================== 非阻塞口径 ====================
  *   Task 只推进定时器和重发，单次不等待；收包在 Esp12 回调里逐字节喂解析器。
  *   PUBLISH 发送按 MQTT 规范编码变长剩余长度（受 512B 帧缓冲上限）；
  *   接收拆帧仍按 1 字节剩余长度处理（当前服务端下行帧都远小于 128B）。
  */
#include "mqtt_tcp.h"

#include <stdio.h>
#include <string.h>

#include "CompetitionConfig.h"
#include "radiolink.h"
#include "board.h"              /* Board_Millis / Timer_Expired / Timer_Timeout */

/* ==================== 常量 ==================== */

#define MQTT_TCP_KEEPALIVE_S    60U     /* CONNECT 里的 Keep Alive（秒） */
#define MQTT_TCP_PING_MS        25000U  /* 25s 发一次 PINGREQ（< keepalive） */
#define MQTT_TCP_STALE_MS       300000U /* 5min 收不到服务端报文才判掉线：MQTT keepalive
                                           由 PINGREQ/PINGRESP 保证，别用短超时把空闲误判成断线 */
#define MQTT_TCP_RETRY_MS       5000U   /* CONNECT/SUBACK 超时重试间隔 */
#define MQTT_TCP_RETRY_MAX      3U      /* 连续重试上限，之后回 IDLE */
#define MQTT_TCP_RX_STALE_MS    600U    /* 半包拆帧超时：一次丢字节后不让 rx_phase 永远卡死 */
#define MQTT_TCP_RESUB_MS       20000U  /* READY 后周期重订阅：修复平台侧静默丢订阅 */
#define MQTT_TCP_FRAME_MAX      512U    /* 单帧上限，与 ESP12_FRAME_MAX 对齐 */
#define MQTT_TCP_PKT_ID         0x0001U /* SUBSCRIBE 包 ID */

/* 固定报头类型（高 4 位） */
#define MQTT_TCP_T_CONNECT      0x10U
#define MQTT_TCP_T_CONNACK      0x20U
#define MQTT_TCP_T_PUBLISH      0x30U
#define MQTT_TCP_T_SUBSCRIBE    0x80U
#define MQTT_TCP_T_SUBACK       0x90U
#define MQTT_TCP_T_PINGREQ      0xC0U
#define MQTT_TCP_T_PINGRESP     0xD0U

/* ==================== 状态 ==================== */

typedef enum
{
    MQTT_TCP_IDLE = 0,
    MQTT_TCP_CONNECT,
    MQTT_TCP_SUBSCRIBE,
    MQTT_TCP_READY
} mqtt_tcp_state_t;

static struct
{
    mqtt_tcp_state_t st;
    uint32_t t_step;        /* 本步基准（超时/重试） */
    uint32_t t_ping;        /* 上次 PING 时刻 */
    uint32_t t_last;        /* 上次收到服务端报文时刻 */
    uint32_t t_rx;          /* 上次收到串口字节时刻（半包超时用） */
    uint32_t t_sub;         /* 上次发送 SUBSCRIBE 时刻（READY 周期重订阅） */
    uint8_t  retry;         /* 本步已重试次数 */

    /* 收包拆帧：固定头 + 1 字节剩余长度 + body */
    uint8_t  rx[MQTT_TCP_FRAME_MAX];
    uint16_t rx_len;        /* 已收总字节数 */
    uint16_t rx_need;       /* 本帧总长度 = 2 + remaining */
    uint8_t  rx_phase;      /* 0=等固定头 1=等剩余长度 2=等 body */

    void (*cb)(const uint8_t *data, uint16_t len);   /* 服务端下行 payload */
} s_mq;

/* 组包缓冲放静态区：栈只有 1KB */
static uint8_t s_pkt[MQTT_TCP_FRAME_MAX];

/* ==================== 内部函数声明 ==================== */

static uint16_t mqtt_build_connect(uint16_t *remain);
static uint16_t mqtt_build_subscribe(uint16_t *remain);
static uint16_t mqtt_build_publish(const char *payload, uint16_t *remain);
static uint8_t  mqtt_encode_rem_len(uint16_t remain, uint8_t *out);
static bool mqtt_send_frame(uint16_t len, uint16_t remain);
static bool mqtt_do_connect(void);
static bool mqtt_do_subscribe(void);
static void mqtt_rx_byte(uint8_t b);
static void mqtt_dispatch(void);

/* ==================== 组包 ==================== */

/**
  * 函    数：组 CONNECT 报文到 s_pkt（clean session + username/password）
  * 参    数：remain 输出剩余长度
  * 返 回 值：帧总长度，0 = 失败
  */
static uint16_t mqtt_build_connect(uint16_t *remain)
{
    const char *cid = CELL_MQTT_CLIENT_ID;
    const char *usr = CELL_MQTT_USER;
    const char *pwd = CELL_MQTT_PASS;
    uint16_t cid_n = (uint16_t)strlen(cid);
    uint16_t usr_n = (uint16_t)strlen(usr);
    uint16_t pwd_n = (uint16_t)strlen(pwd);
    uint16_t r = (uint16_t)(10U + 2U + cid_n + 2U + usr_n + 2U + pwd_n);
    uint16_t p = 0U;

    if (r >= 128U)
    {
        return 0U;                  /* 本客户端只处理 1 字节剩余长度 */
    }
    s_pkt[p++] = MQTT_TCP_T_CONNECT;
    s_pkt[p++] = (uint8_t)r;

    /* 可变头：协议名 "MQTT" + 级别 4 + 标志 0xC2 + keepalive */
    s_pkt[p++] = 0x00U;  s_pkt[p++] = 0x04U;
    s_pkt[p++] = 'M';    s_pkt[p++] = 'Q';
    s_pkt[p++] = 'T';    s_pkt[p++] = 'T';
    s_pkt[p++] = 0x04U;
    s_pkt[p++] = 0xC2U;  /* clean session | username | password */
    s_pkt[p++] = (uint8_t)((MQTT_TCP_KEEPALIVE_S >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(MQTT_TCP_KEEPALIVE_S & 0xFFU);

    /* 载荷：Client ID / User / Pass = 2 字节长度 + 内容 */
    s_pkt[p++] = (uint8_t)((cid_n >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(cid_n & 0xFFU);
    memcpy(&s_pkt[p], cid, cid_n);  p = (uint16_t)(p + cid_n);
    s_pkt[p++] = (uint8_t)((usr_n >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(usr_n & 0xFFU);
    memcpy(&s_pkt[p], usr, usr_n);  p = (uint16_t)(p + usr_n);
    s_pkt[p++] = (uint8_t)((pwd_n >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(pwd_n & 0xFFU);
    memcpy(&s_pkt[p], pwd, pwd_n);  p = (uint16_t)(p + pwd_n);

    *remain = r;
    return p;
}

/**
  * 函    数：组 SUBSCRIBE 报文（订阅平台下行 Topic，QoS0）
  * 参    数：remain 输出剩余长度
  * 返 回 值：帧总长度，0 = 失败
  */
static uint16_t mqtt_build_subscribe(uint16_t *remain)
{
    const char *topic = CELL_MQTT_SUB_TOPIC;
    uint16_t topic_n = (uint16_t)strlen(topic);
    uint16_t r = (uint16_t)(2U + 2U + topic_n + 1U);
    uint16_t p = 0U;

    if ((r >= 128U) || (topic_n == 0U))
    {
        return 0U;
    }
    s_pkt[p++] = MQTT_TCP_T_SUBSCRIBE | 0x02U;   /* SUBSCRIBE 固定头必须带 QoS1 位 */
    s_pkt[p++] = (uint8_t)r;
    s_pkt[p++] = (uint8_t)((MQTT_TCP_PKT_ID >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(MQTT_TCP_PKT_ID & 0xFFU);
    s_pkt[p++] = (uint8_t)((topic_n >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(topic_n & 0xFFU);
    memcpy(&s_pkt[p], topic, topic_n);  p = (uint16_t)(p + topic_n);
    s_pkt[p++] = 0x00U;                         /* 请求 QoS0 */

    *remain = r;
    return p;
}

/**
  * 函    数：组 PUBLISH(QoS0) 报文到 s_pkt
  * 参    数：payload JSON；remain 输出剩余长度
  * 返 回 值：帧总长度，0 = 失败
  * 注    意：剩余长度超过 127 时按 MQTT 变长整数编码（本工程最大 2 字节）。
  */
static uint16_t mqtt_build_publish(const char *payload, uint16_t *remain)
{
    const char *topic = CELL_MQTT_PUB_TOPIC;
    uint16_t topic_n;
    uint16_t payload_n;
    uint16_t r;
    uint16_t p = 0U;
    uint8_t  enc[3];
    uint8_t  enc_n;
    uint8_t  i;
    uint32_t total;

    if (payload == NULL)
    {
        return 0U;
    }
    topic_n = (uint16_t)strlen(topic);
    payload_n = (uint16_t)strlen(payload);
    total = 2U + (uint32_t)topic_n + (uint32_t)payload_n;
    if ((topic_n == 0U) || (total > 0xFFFFUL))
    {
        return 0U;
    }
    r = (uint16_t)total;
    enc_n = mqtt_encode_rem_len(r, enc);
    if (((uint32_t)1U + (uint32_t)enc_n + (uint32_t)r) > (uint32_t)sizeof(s_pkt))
    {
        return 0U;
    }

    s_pkt[p++] = MQTT_TCP_T_PUBLISH;            /* QoS0, retain=0 */
    for (i = 0U; i < enc_n; i++)
    {
        s_pkt[p++] = enc[i];
    }
    s_pkt[p++] = (uint8_t)((topic_n >> 8) & 0xFFU);
    s_pkt[p++] = (uint8_t)(topic_n & 0xFFU);
    memcpy(&s_pkt[p], topic, topic_n);  p = (uint16_t)(p + topic_n);
    memcpy(&s_pkt[p], payload, payload_n);  p = (uint16_t)(p + payload_n);

    *remain = r;
    return p;
}

/**
  * 函    数：把 s_pkt 交给 WiFi 链路（只入队）
  * 参    数：len 帧长；remain 剩余长度（仅用于日志）
  * 返 回 值：true = 入队成功
  */
static bool mqtt_send_frame(uint16_t len, uint16_t remain)
{
    (void)remain;
    if ((len == 0U) || !RadioLink_Ready(RL_MOD_WIFI))
    {
        return false;
    }
    return RadioLink_Send(RL_MOD_WIFI, s_pkt, len);
}

/**
  * 函    数：组并发 CONNECT
  * 参    数：无
  * 返 回 值：true = 已入队
  */
static bool mqtt_do_connect(void)
{
    uint16_t remain = 0U;
    uint16_t len = mqtt_build_connect(&remain);
    return mqtt_send_frame(len, remain);
}

/**
  * 函    数：组并发 SUBSCRIBE
  * 参    数：无
  * 返 回 值：true = 已入队
  */
static bool mqtt_do_subscribe(void)
{
    uint16_t remain = 0U;
    uint16_t len = mqtt_build_subscribe(&remain);
    return mqtt_send_frame(len, remain);
}

/* ==================== 收包：二进制帧拆包 ==================== */

/**
  * 函    数：一帧收齐后按类型分发（body 从 s_pkt[2] 起，长度只占 1 字节）
  * 参    数：无
  * 返 回 值：无
  */
static void mqtt_dispatch(void)
{
    uint8_t  type = (uint8_t)(s_mq.rx[0] & 0xF0U);
    uint16_t n = (uint16_t)(s_mq.rx_len - 2U);   /* body 长度 */
    const uint8_t *body = &s_mq.rx[2];

    s_mq.t_last = Board_Millis();

    if (type == MQTT_TCP_T_CONNACK)
    {
        if ((n >= 2U) && (body[1] == 0U))
        {
            printf("[MQTT] CONNACK ok\r\n");
            s_mq.st = MQTT_TCP_SUBSCRIBE;
            s_mq.t_step = Board_Millis();
            s_mq.t_ping = Board_Millis();
            s_mq.t_sub = Board_Millis();
            s_mq.retry = 0U;
            (void)mqtt_do_subscribe();
        }
        else
        {
            printf("[MQTT] CONNACK reject\r\n");
            s_mq.st = MQTT_TCP_IDLE;
            s_mq.t_step = Board_Millis();
        }
        return;
    }

    if (type == MQTT_TCP_T_SUBACK)
    {
        if ((n < 3U) || (body[2] != 0U))
        {
            printf("[MQTT] SUBACK reject rc=0x%02X\r\n",
                   (n >= 3U) ? (unsigned)body[2] : 0x80U);
            s_mq.st = MQTT_TCP_IDLE;
            s_mq.t_step = Board_Millis();
            return;
        }
        printf("[MQTT] SUBACK ok\r\n");
        s_mq.st = MQTT_TCP_READY;
        s_mq.retry = 0U;
        return;
    }

    if (type == MQTT_TCP_T_PINGRESP)
    {
        return;                     /* t_last 已更新 */
    }

    if (type == MQTT_TCP_T_PUBLISH)
    {
        uint16_t topic_n;
        uint16_t payload_n;

        if (n < 3U)
        {
            return;
        }
        topic_n = (uint16_t)(((uint16_t)body[0] << 8) | body[1]);
        if ((topic_n == 0U) || ((uint16_t)(topic_n + 2U) > n))
        {
            return;
        }
        payload_n = (uint16_t)(n - topic_n - 2U);
        if ((payload_n > 0U) && (s_mq.cb != NULL))
        {
            printf("[MQTT] downlink %uB\r\n", (unsigned)payload_n);
            s_mq.cb(&body[2U + topic_n], payload_n);
        }
        return;
    }

    /* 其它类型忽略 */
}

/**
  * 函    数：喂一个字节进 MQTT 拆帧器
  * 参    数：b 字节
  * 返 回 值：无
  */
static void mqtt_rx_byte(uint8_t b)
{
    if (s_mq.rx_phase == 0U)
    {
        uint8_t type = (uint8_t)(b & 0xF0U);

        if ((type != MQTT_TCP_T_CONNACK) && (type != MQTT_TCP_T_SUBACK) &&
            (type != MQTT_TCP_T_PUBLISH) && (type != MQTT_TCP_T_PINGRESP))
        {
            return;                 /* 不是我们要收的类型，丢掉 */
        }
        s_mq.rx[0] = b;
        s_mq.rx_len = 1U;
        s_mq.rx_need = 0U;
        s_mq.rx_phase = 1U;
        return;
    }

    if (s_mq.rx_phase == 1U)
    {
        uint16_t remain = b;

        s_mq.rx[1] = b;
        s_mq.rx_len = 2U;
        if ((remain == 0U) || ((uint32_t)remain + 2U > (uint32_t)sizeof(s_mq.rx)))
        {
            s_mq.rx_phase = 0U;     /* 本工程不会遇到多字节长度；异常就丢 */
            return;
        }
        s_mq.rx_need = (uint16_t)(remain + 2U);
        s_mq.rx_phase = 2U;
        return;
    }

    s_mq.rx[s_mq.rx_len++] = b;
    if (s_mq.rx_len >= s_mq.rx_need)
    {
        mqtt_dispatch();
        s_mq.rx_len = 0U;
        s_mq.rx_need = 0U;
        s_mq.rx_phase = 0U;
    }
}

/* ==================== 对外接口 ==================== */

/**
  * 函    数：注册服务端下行 payload 回调
  * 参    数：cb 回调（NULL = 注销）
  * 返 回 值：无
  */
void MqttTcp_SetRxHandler(void (*cb)(const uint8_t *data, uint16_t len))
{
    s_mq.cb = cb;
}

/**
  * 函    数：初始化 MQTT 客户端状态
  * 参    数：无
  * 返 回 值：无
  * 注    意：不在这里发报文，等 WiFi ready 后由 Task 发 CONNECT。
  */
void MqttTcp_Init(void)
{
    void (*cb)(const uint8_t *, uint16_t) = s_mq.cb;

    memset(&s_mq, 0, sizeof(s_mq));
    s_mq.cb = cb;
    s_mq.st = MQTT_TCP_IDLE;
    s_mq.t_step = Board_Millis();
    s_mq.t_ping = s_mq.t_step;
    s_mq.t_last = s_mq.t_step;
    s_mq.t_rx   = s_mq.t_step;
    s_mq.t_sub  = s_mq.t_step;
    printf("[MQTT] init host=%s:%s\r\n", CELL_MQTT_HOST, CELL_MQTT_PORT);
}

/**
  * 函    数：主循环周期任务：握手推进 + 保活 + 掉线重连
  * 参    数：无
  * 返 回 值：无
  */
void MqttTcp_Task(void)
{
    uint32_t now = Board_Millis();

    if (!RadioLink_Ready(RL_MOD_WIFI))
    {
        if (s_mq.st != MQTT_TCP_IDLE)
        {
            s_mq.st = MQTT_TCP_IDLE;
            s_mq.retry = 0U;
            s_mq.rx_phase = 0U;
            printf("[MQTT] wifi lost, reset\r\n");
        }
        return;
    }

    /* 半包拆帧兜底：串口偶发丢字节/残字节后，不要永远等一帧凑齐 */
    if ((s_mq.rx_phase != 0U) && Timer_Timeout(&s_mq.t_rx, MQTT_TCP_RX_STALE_MS))
    {
        s_mq.rx_phase = 0U;
        s_mq.rx_len = 0U;
        s_mq.rx_need = 0U;
        printf("[MQTT] rx partial timeout, reset parser\r\n");
    }

    switch (s_mq.st)
    {
        case MQTT_TCP_IDLE:
            if (Timer_Timeout(&s_mq.t_step, MQTT_TCP_RETRY_MS) != 0U)
            {
                s_mq.st = MQTT_TCP_CONNECT;
                s_mq.t_step = now;
                s_mq.retry = 0U;
                (void)mqtt_do_connect();
                printf("[MQTT] CONNECT sent\r\n");
            }
            break;

        case MQTT_TCP_CONNECT:
            if (Timer_Timeout(&s_mq.t_step, MQTT_TCP_RETRY_MS) != 0U)
            {
                s_mq.retry++;
                if (s_mq.retry >= MQTT_TCP_RETRY_MAX)
                {
                    s_mq.st = MQTT_TCP_IDLE;
                    s_mq.t_step = now;
                    s_mq.rx_phase = 0U;
                    printf("[MQTT] no CONNACK, restart\r\n");
                }
                else
                {
                    s_mq.t_step = now;
                    (void)mqtt_do_connect();
                }
            }
            break;

        case MQTT_TCP_SUBSCRIBE:
            if (Timer_Timeout(&s_mq.t_step, MQTT_TCP_RETRY_MS) != 0U)
            {
                s_mq.retry++;
                if (s_mq.retry >= MQTT_TCP_RETRY_MAX)
                {
                    s_mq.st = MQTT_TCP_IDLE;
                    s_mq.t_step = now;
                    s_mq.rx_phase = 0U;
                    printf("[MQTT] no SUBACK, restart\r\n");
                }
                else
                {
                    s_mq.t_step = now;
                    (void)mqtt_do_subscribe();
                }
            }
            break;

        case MQTT_TCP_READY:
            /* 周期重订阅：平台/链路静默丢订阅时自动恢复，不用重启网关 */
            if (Timer_Expired(&s_mq.t_sub, MQTT_TCP_RESUB_MS) != 0U)
            {
                if (mqtt_do_subscribe())
                {
                    printf("[MQTT] resubscribe\r\n");
                }
            }
            if (Timer_Expired(&s_mq.t_ping, MQTT_TCP_PING_MS) != 0U)
            {
                s_pkt[0] = MQTT_TCP_T_PINGREQ;
                s_pkt[1] = 0x00U;
                (void)mqtt_send_frame(2U, 0U);
            }
            if (Timer_Timeout(&s_mq.t_last, MQTT_TCP_STALE_MS) != 0U)
            {
                printf("[MQTT] stale, reconnect\r\n");
                s_mq.st = MQTT_TCP_IDLE;
                s_mq.t_step = now;
                s_mq.rx_phase = 0U;
            }
            break;

        default:
            s_mq.st = MQTT_TCP_IDLE;
            s_mq.t_step = now;
            break;
    }
}

/**
  * 函    数：链路是否完成 MQTT 握手
  * 参    数：无
  * 返 回 值：true = READY
  */
bool MqttTcp_Ready(void)
{
    return (s_mq.st == MQTT_TCP_READY) ? true : false;
}

/**
  * 函    数：按 MQTT 3.1.1 规范把剩余长度编码成 1~3 字节变长整数
  * 参    数：remain 剩余长度；out 输出缓冲（至少 3 字节）
  * 返 回 值：写入字节数
  * 注    意：每字节低 7 位存数值，最高位表示后面还有字节；十进制 151 编成 97 01。
  */
static uint8_t mqtt_encode_rem_len(uint16_t remain, uint8_t *out)
{
    uint8_t n = 0U;
    uint8_t b;

    do
    {
        b = (uint8_t)(remain % 128U);
        remain = (uint16_t)(remain / 128U);
        if (remain > 0U)
        {
            b = (uint8_t)(b | 0x80U);
        }
        out[n++] = b;
    } while (remain > 0U);

    return n;
}

/**
  * 函    数：把一条 JSON 按 PUB_TOPIC 封成 MQTT PUBLISH(QoS0) 发出
  * 参    数：payload NUL 结尾的 JSON
  * 返 回 值：true = 已入队
  */
bool MqttTcp_Publish(const char *payload)
{
    uint16_t remain = 0U;
    uint16_t len = mqtt_build_publish(payload, &remain);

    if (len == 0U)
    {
        printf("[MQTT] publish too long\r\n");
        return false;
    }
    s_mq.t_last = Board_Millis();
    return mqtt_send_frame(len, remain);
}

/**
  * 函    数：ESP-12F 透传收到的原始字节流入口
  * 参    数：data 字节；len 长度
  * 返 回 值：无
  */
void MqttTcp_OnRx(const uint8_t *data, uint16_t len)
{
    uint16_t i;

    if ((data == NULL) || (len == 0U))
    {
        return;
    }
    s_mq.t_rx = Board_Millis();
    for (i = 0U; i < len; i++)
    {
        mqtt_rx_byte(data[i]);
    }
}

/**
  * 函    数：当前状态短名
  * 参    数：无
  * 返 回 值：静态字符串
  */
const char *MqttTcp_StateStr(void)
{
    switch (s_mq.st)
    {
        case MQTT_TCP_IDLE:       return "idle";
        case MQTT_TCP_CONNECT:    return "connect";
        case MQTT_TCP_SUBSCRIBE:  return "subscribe";
        case MQTT_TCP_READY:      return "ready";
        default:                  return "unknown";
    }
}

/**
  * 函    数：纯软件自检：组包不碰串口
  * 参    数：无
  * 返 回 值：0 = 全过；1 = CONNECT 组包错；2 = SUBSCRIBE 错；
  *           3 = PUBLISH / 剩余长度编码错
  */
int MqttTcp_SelfTest(void)
{
    uint16_t remain = 0U;
    uint16_t len;
    uint16_t topic_n = (uint16_t)strlen(CELL_MQTT_PUB_TOPIC);
    uint16_t payload_n;
    uint8_t  enc[3];
    uint8_t  enc_n;
    char     payload[161];

    len = mqtt_build_connect(&remain);
    if ((len == 0U) || (s_pkt[0] != MQTT_TCP_T_CONNECT) || (s_pkt[1] != (uint8_t)remain))
    {
        return 1;
    }
    len = mqtt_build_subscribe(&remain);
    if ((len == 0U) || ((s_pkt[0] & 0xF0U) != MQTT_TCP_T_SUBSCRIBE))
    {
        return 2;
    }
    len = mqtt_build_publish("{\"id\":\"led\",\"value\":\"50\"}", &remain);
    if ((len == 0U) || (s_pkt[0] != MQTT_TCP_T_PUBLISH) ||
        (s_pkt[1] != (uint8_t)remain) || (len != (uint16_t)(remain + 2U)))
    {
        return 3;
    }

    /* 剩余长度编码边界：127 一字节，128 两字节，151 = 0x97 0x01 */
    enc_n = mqtt_encode_rem_len(127U, enc);
    if ((enc_n != 1U) || (enc[0] != 0x7FU))
    {
        return 3;
    }
    enc_n = mqtt_encode_rem_len(128U, enc);
    if ((enc_n != 2U) || (enc[0] != 0x80U) || (enc[1] != 0x01U))
    {
        return 3;
    }
    enc_n = mqtt_encode_rem_len(151U, enc);
    if ((enc_n != 2U) || (enc[0] != 0x97U) || (enc[1] != 0x01U))
    {
        return 3;
    }

    /* 实际长 PUBLISH：按当前 topic 反推 payload 长度，凑出 remaining=151 */
    if (topic_n >= 149U)
    {
        return 3;
    }
    payload_n = (uint16_t)(151U - 2U - topic_n);
    if ((payload_n == 0U) || (payload_n > 160U))
    {
        return 3;
    }
    memset(payload, 'A', payload_n);
    payload[payload_n] = '\0';

    len = mqtt_build_publish(payload, &remain);
    if ((len == 0U) || (s_pkt[0] != MQTT_TCP_T_PUBLISH) || (remain != 151U) ||
        (s_pkt[1] != 0x97U) || (s_pkt[2] != 0x01U) ||
        (len != (uint16_t)(1U + 2U + remain)))
    {
        return 3;
    }
    return 0;
}
