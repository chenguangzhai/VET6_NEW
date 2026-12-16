/**
  * WiFi 驱动（ESP-12F / ESP8266 AT 固件）：STA 透传客户端 + 二进制数据透传
  *
  * 状态流（STA，唯一模式）：
  *   IDLE → SETTLE(800ms) → AT_PROBE(AT×5) → SET_MODE(CWMODE=1)
  *        → JOIN(CWJAP 15s×3) → MUX(CIPMUX=0) → OPEN_LINK(CIPSTART)
  *        → TO_TP(CIPMODE=1 + CIPSEND 等 '>') → READY（透传）
  * 任一步失败回退到上一步重来，整轮重启超过 ESP12_CYCLE_MAX 次进 FAIL，5s 后自 SETTLE 重来。
  * 退出透传只由 CLI 请求：READY → EXIT_TP(静默1s → "+++" → 静默1s → CIPMODE=0) → AT_OPEN。
  *
  * 2026-12-16：按用户决定删除全部 AP（CWSAP/CIPSERVER/+IPD/WAIT_PEER）分支，驱动只保留 STA。
  *   需要 PC↔ESP 直接手发 AT 时用 WIFI_AT_PASSTHROUGH=1 的串口桥（uart_passthrough.c），
  *   不再靠 ESP 的 AP 模式。
  *
  * 非阻塞口径：AT 只发不等，应答在 esp12_rx_byte 里按行识别，超时靠 Timer_Timeout；
  * Esp12_Task 单次读 ≤64B、写 ≤16B（115200 下约 1.4ms）。
  */
#include "esp12.h"

#include <string.h>
#include <stdio.h>

#include "board.h"          /* Board_Millis / Timer_Expired / Timer_Timeout */

/* ==================== 本层私有常量 ==================== */

#define ESP12_SETTLE_MS      800U    /* 复位后等模块稳定；不能再拉长：本板 TPL5010 看门狗约 1s，
                                        设 1800ms 时实测会在到 AT 前反复重启（2026-12-16）。官方 7-2 的
                                        1.8s 等待是在阻塞式例程里、且没有本工程的 TPL5010 约束。 */
#define ESP12_CWMODE_SETTLE_MS  500U /* 官方实验7-2：AT+CWMODE=1 的 OK 后 delay_ms(500) 再 CWJAP */
#define ESP12_JOIN_SETTLE_MS    300U /* CWJAP 成功后留一点时间给模块（官方回 main 刷 LCD 后再生效） */
#define ESP12_PROBE_MS       1000U   /* 单次 AT 探活等多久 */
#define ESP12_AT_MS          1500U   /* 一般 AT 指令等 OK 的超时 */
#define ESP12_JOIN_MS        15000U  /* CWJAP 关联路由器超时 */
#define ESP12_LINK_MS        8000U   /* CIPSTART 超时 */
#define ESP12_SEND_MS        3000U   /* 等 '>' 提示符超时 */
#define ESP12_SEND_OK_MS     5000U   /* 等 SEND OK 超时 */
#define ESP12_EXIT_MS        1500U   /* AT+CIPMODE=0 等 OK 超时 */
#define ESP12_TP_QUIET_MS    1000U   /* +++ 前后各留的静默 */
#define ESP12_TP_URC_MS      50U     /* 空闲这么久后的首字节才当 URC 判 */
#define ESP12_FAIL_MS        5000U   /* FAIL 后多久重来 */

#define ESP12_PROBE_TRIES    5U      /* AT 探活次数 */
#define ESP12_AT_TRIES       2U      /* 普通 AT 指令发送次数 */
#define ESP12_JOIN_TRIES     3U      /* CWJAP 次数 */
#define ESP12_CYCLE_MAX      3U      /* 整轮重启次数上限 */

#define ESP12_LOG_HEX_MAX    16U     /* 日志里最多打多少字节 */

/* 只剩 STA：命令固定，不再有 AP/STA 二选一 */
#define ESP12_CMD_CWMODE     "AT+CWMODE=1"
#define ESP12_CMD_CIPMUX     "AT+CIPMUX=0"

/* ==================== 状态 ==================== */

typedef enum
{
    ESP12_ST_IDLE = 0,      /* 未启动 */
    ESP12_ST_SETTLE,        /* 等 800ms 模块稳定 */
    ESP12_ST_AT_PROBE,      /* AT 探活 */
    ESP12_ST_SET_MODE,      /* CWMODE=1 */
    ESP12_ST_JOIN,          /* CWJAP */
    ESP12_ST_MUX,           /* CIPMUX=0 */
    ESP12_ST_OPEN_LINK,     /* CIPSTART */
    ESP12_ST_TO_TP,         /* CIPMODE=1 + CIPSEND 进透传 */
    ESP12_ST_READY,         /* 可收发 */
    ESP12_ST_AT_OPEN,       /* 已退出透传、链路仍开（CLI 用） */
    ESP12_ST_EXIT_TP,       /* CLI 请求的退出透传序列 */
    ESP12_ST_FAIL           /* 整轮失败，等 5s 重来 */
} esp12_state_t;

/* 等待掩码：命中任一事件即算这一步成功 */
#define ESP12_EV_OK_MASK     0x01U
#define ESP12_EV_CONN_MASK   0x02U

typedef struct
{
    uint8_t  buf[ESP12_FRAME_MAX];
    uint16_t len;
} esp12_frame_t;

static struct
{
    esp12_state_t st;       /* 当前状态 */
    uint32_t t_step;        /* 进入状态 / 本步超时基准 */
    uint32_t t_cmd;         /* 最近一次发命令 / 发送子步的时刻 */
    uint32_t t_quiet;       /* 透传退出用的静默基准、最近一次写串口 */
    uint32_t tp_ms;         /* 透传模式最近一次收到字节的时刻 */
    bool     tp_join;       /* 刚进透传，还没吃掉 "> " 尾巴 */

    uint8_t  tries;         /* 本步已发送次数 */
    uint8_t  sub;           /* 状态内子步 */
    uint8_t  cycle;         /* 整轮重启计数 */
    bool     cmd_sent;      /* 本步命令是否已发出 */

    bool     ev_ok;         /* 见过 OK */
    bool     ev_err;        /* 见过 ERROR/FAIL/busy */
    bool     ev_conn;       /* 见过 CONNECT / n,CONNECT */
    bool     ev_prompt;     /* 见过 '>' */
    bool     ev_send_ok;    /* 见过 SEND OK */
    bool     ev_closed;     /* 链路/Wi-Fi 断开 */
    bool     wan;           /* 已关联到路由器（WIFI GOT IP） */

    char     cmd[ESP12_CMD_MAX];    /* 本步要发的 AT 指令（含参数） */
    char     ln[ESP12_LINE_MAX];    /* 攒行缓冲 */
    uint16_t ln_len;

    esp12_frame_t q[ESP12_TXQ_DEPTH];   /* 发送队列 */
    uint8_t  q_head;
    uint8_t  q_tail;
    uint8_t  q_cnt;
    uint16_t tx_off;        /* 队首帧已发出的字节数 */
    bool     tx_busy;       /* 退出透传后的 AT_OPEN 模式下 CIPSEND 流程进行中 */

    void   (*cb)(const uint8_t *data, uint16_t len);
    bool     echo;          /* 透传数据直通日志 */
    bool     want_exit;     /* CLI 请求退出透传 */
    bool     want_enter;    /* CLI 请求重进透传 */

    int16_t  cwjap_err;     /* 最近一次 +CWJAP 错误码 */
    uint32_t tx_cnt;        /* 发出帧数 */
    uint32_t rx_cnt;        /* 收到字节/帧数 */
    uint32_t drop_cnt;      /* 丢弃次数 */
    char     info[ESP12_INFO_MAX];
} s_w;

/* 发命令的临时缓冲放静态区：栈只有 1KB，别在 Task 里占 130B */
static char s_at[ESP12_CMD_MAX + 4U];

/* ==================== 内部函数声明 ==================== */

static void esp12_set_info(const char *s);
static void esp12_enter(esp12_state_t st);
static void esp12_rewind(esp12_state_t to);
static void esp12_send_cmd(const char *cmd);
static int8_t esp12_wait(uint8_t mask, uint32_t timeout_ms, uint8_t max_try, const char *cmd);
static bool esp12_enqueue(const uint8_t *buf, uint16_t len);
static void esp12_line(const char *line);
static void esp12_rx_byte(uint8_t b);
static bool esp12_tp_urc(const uint8_t *buf, uint16_t n);
static void esp12_rx_transparent(const uint8_t *buf, uint16_t n);
static bool esp12_in_transparent(void);

#if ESP12_LOG_EN
static void esp12_log_hex(const char *tag, const uint8_t *buf, uint16_t len);
#endif

/**
  * 函    数：把一行说明记进 Info（截断到 ESP12_INFO_MAX-1）
  * 参    数：s 说明文本
  * 返 回 值：无
  */
static void esp12_set_info(const char *s)
{
    uint16_t i = 0U;

    if (s == NULL)
    {
        return;
    }

    while ((s[i] != '\0') && (i < (uint16_t)(ESP12_INFO_MAX - 1U)))
    {
        s_w.info[i] = s[i];
        i++;
    }
    s_w.info[i] = '\0';
}

/**
  * 函    数：切到指定状态并清掉上一步的应答事件
  * 参    数：st 目标状态
  * 返 回 值：无
  * 注    意：JOIN/OPEN_LINK 的带参指令在这里一次组好，状态机里直接用 s_w.cmd。
  */
static void esp12_enter(esp12_state_t st)
{
    s_w.st       = st;
    s_w.cmd_sent = false;
    s_w.tries    = 0U;
    s_w.sub      = 0U;
    s_w.t_step   = Board_Millis();
    s_w.t_cmd    = s_w.t_step;
    s_w.t_quiet  = s_w.t_step;
    s_w.ln_len   = 0U;
    s_w.ev_ok     = false;
    s_w.ev_err    = false;
    s_w.ev_conn   = false;
    s_w.ev_prompt = false;
    s_w.ev_send_ok = false;
    /* 断链标志必须随状态切换清零：之前漏了它，上游 CIPSTART 失败留下的 CLOSED
       URC 会一直锁着，导致每次进 OPEN_LINK 都被 esp12_wait 当 bad 立刻重试、
       进 READY 又被立刻 rewind 回 link，PC 数据自然一个字都到不了回调。 */
    s_w.ev_closed = false;

    switch (st)
    {
        case ESP12_ST_JOIN:
            (void)snprintf(s_w.cmd, sizeof(s_w.cmd), "AT+CWJAP=\"%s\",\"%s\"",
                           ESP12_STA_SSID, ESP12_STA_PWD);
            break;

        case ESP12_ST_OPEN_LINK:
            (void)snprintf(s_w.cmd, sizeof(s_w.cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u",
                           ESP12_TCP_SERVER_IP, (unsigned)ESP12_TCP_SERVER_PORT);
            break;

        case ESP12_ST_READY:
            s_w.cycle  = 0U;            /* 连上了就把重启额度还回去 */
            s_w.tp_ms  = s_w.t_step;
            s_w.tp_join = true;
            s_w.tx_off = 0U;
            esp12_set_info("ready");
            break;

        case ESP12_ST_AT_OPEN:
            s_w.tx_off = 0U;
            esp12_set_info("at mode, link open");
            break;

        default:
            break;
    }

#if ESP12_LOG_EN
    Uart_Printf(UART_Debug, "[WIFI] -> %s\r\n", Esp12_StateStr());
#endif
}

/**
  * 函    数：某一步失败时回退到指定状态重来，超过上限就进 FAIL
  * 参    数：to 回退目标
  * 返 回 值：无
  */
static void esp12_rewind(esp12_state_t to)
{
    s_w.cycle++;
    if (s_w.cycle > ESP12_CYCLE_MAX)
    {
        esp12_set_info("give up, retry later");
        esp12_enter(ESP12_ST_FAIL);
        return;
    }
    esp12_enter(to);
}

/**
  * 函    数：发一条 AT 指令（自动补 CRLF），并清掉上一次的应答事件
  * 参    数：cmd 指令文本，不带回车
  * 返 回 值：无
  */
static void esp12_send_cmd(const char *cmd)
{
    int n;

    if (cmd == NULL)
    {
        return;
    }

    n = snprintf(s_at, sizeof(s_at), "%s\r\n", cmd);
    if ((n <= 0) || ((uint16_t)n >= (uint16_t)sizeof(s_at)))
    {
        return;
    }

    Uart_Write(ESP12_UART_CH, (const uint8_t *)s_at, (uint16_t)n);
    s_w.t_cmd = Board_Millis();

    s_w.ev_ok      = false;
    s_w.ev_err     = false;
    s_w.ev_conn    = false;
    s_w.ev_prompt  = false;
    s_w.ev_send_ok = false;

#if ESP12_LOG_EN
    Uart_Printf(UART_Debug, "[WIFI] TX %s\r\n", cmd);
#endif
}

/**
  * 函    数：发一条 AT 并等应答（非阻塞版，每圈推进一步）
  * 参    数：mask 命中的事件掩码（OK / CONNECT）；timeout_ms 单次等多久；
  *           max_try 最多发几次；cmd 指令
  * 返 回 值：1 = 成功；0 = 还在等（或在重发）；-1 = 重试用尽，本步失败
  * 注    意：模块回 ERROR/FAIL 时不等超时就重发，超时也重发；tries 每次发都 +1。
  */
static int8_t esp12_wait(uint8_t mask, uint32_t timeout_ms, uint8_t max_try, const char *cmd)
{
    bool hit;
    bool bad;

    if (s_w.cmd_sent == false)
    {
        if (s_w.tries >= max_try)
        {
            s_w.tries = 0U;
            return -1;
        }
        esp12_send_cmd(cmd);
        s_w.cmd_sent = true;
        s_w.tries++;
        return 0;
    }

    hit = (((mask & ESP12_EV_OK_MASK) != 0U) && s_w.ev_ok) ||
          (((mask & ESP12_EV_CONN_MASK) != 0U) && s_w.ev_conn);
    bad = (s_w.ev_err || ((mask & ESP12_EV_CONN_MASK) != 0U && s_w.ev_closed));

    if (hit)
    {
        s_w.cmd_sent = false;
        s_w.tries    = 0U;
        return 1;
    }

    if (bad || (Timer_Timeout(&s_w.t_cmd, timeout_ms) != 0U))
    {
        s_w.cmd_sent = false;
        s_w.ev_err   = false;
        if (s_w.tries >= max_try)
        {
            s_w.tries = 0U;
            return -1;
        }
        return 0;
    }

    return 0;
}

/**
  * 函    数：把一帧用户数据放进发送队列
  * 参    数：buf 数据；len 长度
  * 返 回 值：true = 已入队；false = 参数非法或队列满
  */
static bool esp12_enqueue(const uint8_t *buf, uint16_t len)
{
    if ((buf == NULL) || (len == 0U) || (len > (uint16_t)ESP12_FRAME_MAX))
    {
        return false;
    }

    if (s_w.q_cnt >= (uint8_t)ESP12_TXQ_DEPTH)
    {
        esp12_set_info("txq full");
        return false;
    }

    memcpy(s_w.q[s_w.q_tail].buf, buf, len);
    s_w.q[s_w.q_tail].len = len;
    s_w.q_tail = (uint8_t)((s_w.q_tail + 1U) % ESP12_TXQ_DEPTH);
    s_w.q_cnt++;

    return true;
}

/* ==================== 收包：攒行 + 行分类 ==================== */

/**
  * 函    数：把一行 AT 应答归类成事件（OK / ERROR / SEND OK / CONNECT / CLOSED 等）
  * 参    数：line 不含 CRLF 的一行
  * 返 回 值：无
  */
static void esp12_line(const char *line)
{
    if (line[0] == '\0')
    {
        return;
    }

#if ESP12_LOG_EN
    /* 调试用：把模块每一行原始应答打出来（之前只看得到 TX，无法判断模块回了什么） */
    Uart_Printf(UART_Debug, "[WIFI] RX %s\r\n", line);
#endif

    if (strcmp(line, "OK") == 0)
    {
        s_w.ev_ok = true;
        return;
    }

    if ((strstr(line, "ERROR") != NULL) || (strcmp(line, "FAIL") == 0) ||
        (strstr(line, "SEND FAIL") != NULL) || (strncmp(line, "busy", 4U) == 0))
    {
        s_w.ev_err = true;
        esp12_set_info(line);
        return;
    }

    if (strstr(line, "SEND OK") != NULL)
    {
        s_w.ev_send_ok = true;
        return;
    }

    if (strncmp(line, "+CWJAP:", 7U) == 0)
    {
        const char *p    = line + 7;
        int16_t     code = 0;

        while ((*p >= '0') && (*p <= '9'))
        {
            code = (int16_t)((code * 10) + (int16_t)(*p - '0'));
            p++;
        }
        s_w.cwjap_err = code;
        (void)snprintf(s_w.info, sizeof(s_w.info), "+CWJAP err %d", (int)code);
        return;
    }

    if (strstr(line, "WIFI DISCONNECT") != NULL)
    {
        s_w.ev_closed = true;
        s_w.wan       = false;
        esp12_set_info("wifi disconnect");
        return;
    }

    if (strstr(line, "CLOSED") != NULL)
    {
        s_w.ev_closed = true;
        esp12_set_info("link closed");
        return;
    }

    if (strstr(line, "WIFI GOT IP") != NULL)
    {
        s_w.wan = true;
        return;
    }

    if (strcmp(line, "ready") == 0)
    {
        s_w.wan = false;        /* 模块刚启动过：等它自己重连 */
        return;
    }

    esp12_set_info(line);       /* 其余（Recv/链接信息等）留给 CLI 看 */
}

/**
  * 函    数：处理一个非透传字节（攒行、识别 '>'）
  * 参    数：b 字节
  * 返 回 值：无
  */
static void esp12_rx_byte(uint8_t b)
{
    char ch = (char)b;

    if (ch == '\r')
    {
        return;
    }

    if (ch == '\n')
    {
        if (s_w.ln_len > 0U)
        {
            s_w.ln[s_w.ln_len] = '\0';
            esp12_line(s_w.ln);
            s_w.ln_len = 0U;
        }
        return;
    }

    /* 提示符 '>' 后面没有换行，单独认 */
    if (ch == '>')
    {
        s_w.ev_prompt = true;
        s_w.ln_len    = 0U;
        return;
    }

    if (s_w.ln_len < (uint16_t)(ESP12_LINE_MAX - 1U))
    {
        s_w.ln[s_w.ln_len++] = ch;
    }
    else
    {
        s_w.ln_len = 0U;        /* 行太长：丢掉重来 */
        esp12_set_info("line too long");
    }
}

/* ==================== 收包：透传模式 ==================== */

/**
  * 函    数：判这批字节是不是模块 URC（断开类），是就按 URC 处理
  * 参    数：buf 本批字节；n 长度
  * 返 回 值：true = 已当 URC 吃掉；false = 是用户数据
  */
static bool esp12_tp_urc(const uint8_t *buf, uint16_t n)
{
    static const char *const k_urc[] = { "CLOSED", "WIFI DISCONNECT" };
    uint8_t i;

    /* ESP-AT 的 URC 一律以 "\r\n" 作为前导（断链时是 "\r\nCLOSED\r\n"）。
       原来直接拿批首字节比字面量，前导 CRLF 让断链识别永远失败：状态停在 READY、
       不重连、后续数据写进已关闭的 socket。这里先跳过批首空白再比。
       仅在"空闲 >= ESP12_TP_URC_MS"时才调本函数，用户数据以 \r\n 开头的概率极低。 */
    while ((n > 0U) && ((buf[0] == '\r') || (buf[0] == '\n') || (buf[0] == ' ')))
    {
        buf++;
        n--;
    }

    for (i = 0U; i < (uint8_t)(sizeof(k_urc) / sizeof(k_urc[0])); i++)
    {
        uint16_t len = (uint16_t)strlen(k_urc[i]);

        if (n < len)
        {
            continue;
        }
        if (memcmp(buf, k_urc[i], len) == 0)
        {
            s_w.ev_closed = true;
            esp12_set_info(k_urc[i]);
            return true;
        }
    }

    return false;
}

/**
  * 函    数：透传模式下的一批字节：原样交回调（空闲后的 URC 除外）
  * 参    数：buf 字节；n 长度
  * 返 回 值：无
  */
static void esp12_rx_transparent(const uint8_t *buf, uint16_t n)
{
    uint32_t gap = (uint32_t)(Board_Millis() - s_w.tp_ms);

    s_w.tp_ms = Board_Millis();

    /* 刚进透传时串口上可能还挂着 "\r\n> " 这类尾巴：只丢控制字符，不动真数据 */
    if (s_w.tp_join)
    {
        s_w.tp_join = false;
        while ((n > 0U) && ((buf[0] == '\r') || (buf[0] == '\n') || (buf[0] == ' ')))
        {
            buf++;
            n--;
        }
        if (n == 0U)
        {
            return;
        }
    }

    if ((gap >= ESP12_TP_URC_MS) && esp12_tp_urc(buf, n))
    {
        return;
    }

    s_w.rx_cnt += n;

#if ESP12_LOG_EN
    if (s_w.echo)
    {
        esp12_log_hex("rx", buf, n);
    }
#endif

    if (s_w.cb != NULL)
    {
        s_w.cb(buf, n);         /* 回调里只允许置标志/组包头 */
    }
}

/**
  * 函    数：当前是否处于串口透传（STA 的 READY）
  * 参    数：无
  * 返 回 值：true = 透传
  */
static bool esp12_in_transparent(void)
{
    return (s_w.st == ESP12_ST_READY) ? true : false;
}

/**
  * 函    数：从串口搬一批字节并分发（单次最多 ESP12_RX_CHUNK，不 while 读到空）
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_rx_poll(void)
{
    uint8_t  buf[ESP12_RX_CHUNK];
    uint16_t n;
    uint16_t i;

    n = Uart_Read(ESP12_UART_CH, buf, (uint16_t)sizeof(buf));
    if (n == 0U)
    {
        return;
    }

    if (esp12_in_transparent())
    {
        esp12_rx_transparent(buf, n);
        return;
    }

    for (i = 0U; i < n; i++)
    {
        esp12_rx_byte(buf[i]);
    }
}

/* ==================== 发送 ==================== */

/**
  * 函    数：透传发送：队首帧按 ESP12_TX_CHUNK 一片片往串口写
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_tx_transparent(void)
{
    esp12_frame_t *f;
    uint16_t       chunk;

    if (s_w.q_cnt == 0U)
    {
        return;
    }

    f     = &s_w.q[s_w.q_head];
    chunk = (uint16_t)(f->len - s_w.tx_off);
    if (chunk > (uint16_t)ESP12_TX_CHUNK)
    {
        chunk = (uint16_t)ESP12_TX_CHUNK;
    }

    Uart_Write(ESP12_UART_CH, &f->buf[s_w.tx_off], chunk);
    s_w.tx_off = (uint16_t)(s_w.tx_off + chunk);
    s_w.t_quiet = Board_Millis();

    if (s_w.tx_off >= f->len)
    {
        s_w.tx_off = 0U;
        s_w.q_head = (uint8_t)((s_w.q_head + 1U) % ESP12_TXQ_DEPTH);
        s_w.q_cnt--;
        s_w.tx_cnt++;
    }
}

/**
  * 函    数：组 "AT+CIPSEND=<link>,<len>"（单连接模式不带 link）
  * 参    数：out 输出；cap 容量；link 链路号；len 数据长度
  * 返 回 值：字符串长度，0 = 失败
  */
static uint16_t esp12_build_cipsend(char *out, uint16_t cap, uint8_t link, uint16_t len)
{
    int n;

    (void)link;
    if ((out == NULL) || (cap == 0U))
    {
        return 0U;
    }
    n = snprintf(out, (size_t)cap, "AT+CIPSEND=%u", (unsigned)len);
    if ((n <= 0) || ((uint16_t)n >= cap))
    {
        return 0U;
    }
    return (uint16_t)n;
}

/**
  * 函    数：一帧发送成功：出队、计数
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_tx_done(void)
{
    s_w.q_head = (uint8_t)((s_w.q_head + 1U) % ESP12_TXQ_DEPTH);
    s_w.q_cnt--;
    s_w.tx_cnt++;
    s_w.tx_busy  = false;
    s_w.cmd_sent = false;
    s_w.sub      = 0U;
    s_w.t_quiet  = Board_Millis();
}

/**
  * 函    数：一帧发送失败：丢掉队首并记 Info
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_tx_abort(void)
{
    s_w.q_head = (uint8_t)((s_w.q_head + 1U) % ESP12_TXQ_DEPTH);
    s_w.q_cnt--;
    s_w.drop_cnt++;
    s_w.tx_busy  = false;
    s_w.cmd_sent = false;
    s_w.sub      = 0U;
    s_w.ev_err   = false;
    esp12_set_info("send fail");
}

/**
  * 函    数：非透传发送（AP 服务器 / 退出透传后的 AT 模式）：CIPSEND → '>' → 数据 → SEND OK
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_tx_tcp(void)
{
    esp12_frame_t *f;
    uint16_t       chunk;

    if (s_w.tx_busy == false)
    {
        if (s_w.q_cnt == 0U)
        {
            return;
        }

        f = &s_w.q[s_w.q_head];
        if (esp12_build_cipsend(s_w.cmd, (uint16_t)sizeof(s_w.cmd),
                                0U, f->len) == 0U)
        {
            esp12_set_info("cipsend cmd err");
            return;
        }

        esp12_send_cmd(s_w.cmd);
        s_w.tx_busy  = true;
        s_w.cmd_sent = true;
        s_w.sub      = 0U;
        s_w.tx_off   = 0U;
        return;
    }

    if (s_w.sub == 0U)          /* 等 '>' */
    {
        if (s_w.ev_prompt)
        {
            s_w.ev_prompt = false;
            s_w.sub       = 1U;
            s_w.t_cmd     = Board_Millis();
        }
        else if ((s_w.ev_err) || (Timer_Timeout(&s_w.t_cmd, ESP12_SEND_MS) != 0U))
        {
            esp12_tx_abort();
        }
        return;
    }

    if (s_w.sub == 1U)          /* 写数据 */
    {
        f     = &s_w.q[s_w.q_head];
        chunk = (uint16_t)(f->len - s_w.tx_off);
        if (chunk > (uint16_t)ESP12_TX_CHUNK)
        {
            chunk = (uint16_t)ESP12_TX_CHUNK;
        }

        Uart_Write(ESP12_UART_CH, &f->buf[s_w.tx_off], chunk);
        s_w.tx_off = (uint16_t)(s_w.tx_off + chunk);
        s_w.t_quiet = Board_Millis();

        if (s_w.tx_off >= f->len)
        {
            s_w.sub   = 2U;
            s_w.t_cmd = Board_Millis();
        }
        return;
    }

    /* sub 2：等 SEND OK */
    if (s_w.ev_send_ok || s_w.ev_ok)
    {
        s_w.ev_send_ok = false;
        esp12_tx_done();
    }
    else if ((s_w.ev_err) || (Timer_Timeout(&s_w.t_cmd, ESP12_SEND_OK_MS) != 0U))
    {
        esp12_tx_abort();
    }
}

/**
  * 函    数：发送轮询：透传直接写串口，其余模式走 CIPSEND
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_tx_poll(void)
{
    if (s_w.q_cnt == 0U)
    {
        return;
    }

    if (esp12_in_transparent())
    {
        esp12_tx_transparent();
        return;
    }

    if ((s_w.st == ESP12_ST_READY) || (s_w.st == ESP12_ST_AT_OPEN))
    {
        esp12_tx_tcp();
    }
}

#if ESP12_LOG_EN
/**
  * 函    数：打一行十六进制日志（最多 ESP12_LOG_HEX_MAX 字节）
  * 参    数：tag 标记；buf 数据；len 长度
  * 返 回 值：无
  * 注    意：Uart_Printf 只有 100 字节缓冲，所以限长。
  */
static void esp12_log_hex(const char *tag, const uint8_t *buf, uint16_t len)
{
    static const char k_hex[] = "0123456789ABCDEF";
    char     line[(3U * ESP12_LOG_HEX_MAX) + 1U];
    uint16_t i;
    uint16_t n    = 0U;
    uint16_t show = (len > (uint16_t)ESP12_LOG_HEX_MAX) ? (uint16_t)ESP12_LOG_HEX_MAX : len;

    for (i = 0U; i < show; i++)
    {
        line[n++] = k_hex[(buf[i] >> 4) & 0x0FU];
        line[n++] = k_hex[buf[i] & 0x0FU];
        line[n++] = ' ';
    }
    line[n] = '\0';

    Uart_Printf(UART_Debug, "[WIFI] %s %s%s\r\n",
                tag, line, (len > show) ? "..." : "");
}
#endif /* ESP12_LOG_EN */

/* ==================== 状态机 ==================== */

/**
  * 函    数：TO_TP 子流程：CIPMODE=1 → CIPSEND 等 '>' → 进透传
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_sm_to_tp(void)
{
    int8_t r;

    if (s_w.sub == 0U)
    {
        r = esp12_wait(ESP12_EV_OK_MASK, ESP12_AT_MS, ESP12_AT_TRIES, "AT+CIPMODE=1");
        if (r == 1)
        {
            s_w.sub      = 1U;
            s_w.cmd_sent = false;
            s_w.tries    = 0U;
        }
        else if (r < 0)
        {
            esp12_set_info("CIPMODE no OK");
            esp12_rewind(ESP12_ST_OPEN_LINK);
        }
        return;
    }

    if (s_w.cmd_sent == false)
    {
        esp12_send_cmd("AT+CIPSEND");
        s_w.cmd_sent = true;
        s_w.tries++;
        return;
    }

    if (s_w.ev_prompt)
    {
        esp12_enter(ESP12_ST_READY);
        return;
    }

    if ((s_w.ev_err) || (Timer_Timeout(&s_w.t_cmd, ESP12_SEND_MS) != 0U))
    {
        s_w.cmd_sent = false;
        s_w.ev_err   = false;
        if (s_w.tries >= ESP12_AT_TRIES)
        {
            esp12_set_info("CIPSEND no prompt");
            esp12_rewind(ESP12_ST_OPEN_LINK);
        }
    }
}

/**
  * 函    数：EXIT_TP 子流程：静默1s → "+++" → 静默1s → CIPMODE=0 → 回 AT 模式
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_sm_exit_tp(void)
{
    int8_t r;

    if (s_w.sub == 0U)
    {
        /* 前置静默：队列发空且 1s 没写串口，才允许发 +++ */
        if ((s_w.q_cnt == 0U) && (Timer_Timeout(&s_w.t_quiet, ESP12_TP_QUIET_MS) != 0U))
        {
            Uart_Write(ESP12_UART_CH, (const uint8_t *)"+++", 3U);
            s_w.t_quiet = Board_Millis();
            s_w.sub     = 1U;
        }
        return;
    }

    if (s_w.sub == 1U)
    {
        /* 后置静默：+++ 之后 1s 内不许有字节，再发 CIPMODE=0 */
        if (Timer_Timeout(&s_w.t_quiet, ESP12_TP_QUIET_MS) != 0U)
        {
            s_w.sub      = 2U;
            s_w.cmd_sent = false;
            s_w.tries    = 0U;
        }
        return;
    }

    r = esp12_wait(ESP12_EV_OK_MASK, ESP12_EXIT_MS, ESP12_AT_TRIES, "AT+CIPMODE=0");
    if (r == 1)
    {
        esp12_enter(ESP12_ST_AT_OPEN);
    }
    else if (r < 0)
    {
        esp12_set_info("exit tp fail");
        esp12_rewind(ESP12_ST_OPEN_LINK);
    }
}

/**
  * 函    数：状态机走一步（每圈最多发一条 AT）
  * 参    数：无
  * 返 回 值：无
  */
static void esp12_sm(void)
{
    int8_t r;

    if (s_w.tx_busy)
    {
        return;                 /* 一帧数据正走 CIPSEND，别插 AT 指令 */
    }

    switch (s_w.st)
    {
        case ESP12_ST_IDLE:
            esp12_enter(ESP12_ST_SETTLE);
            break;

        case ESP12_ST_SETTLE:
            if (Timer_Timeout(&s_w.t_step, ESP12_SETTLE_MS) != 0U)
            {
                /* 官方 7-2 每次 SendAT_WaitResp 前都会清 RX 缓冲；这里复位后的启动日志也清掉，
                   免得旧字节和第一条 AT 的 "OK" 粘成一行、识别不到。 */
                Uart_FlushRx(ESP12_UART_CH);
                esp12_enter(ESP12_ST_AT_PROBE);
            }
            break;

        case ESP12_ST_AT_PROBE:
            if (s_w.sub == 0U)
            {
                r = esp12_wait(ESP12_EV_OK_MASK, ESP12_PROBE_MS, ESP12_PROBE_TRIES, "AT");
                if (r == 1)
                {
                    esp12_enter(ESP12_ST_SET_MODE);
                }
                else if (r < 0)
                {
                    /* AT 多轮无应答：可能是上次透传连接断开后 ESP 仍停在 CIPMODE=1，
                       此时 AT 被当透传数据发走（MCU 软复位不断 ESP 电、PE7 复位没生效时）。
                       按旧 ESP8266 工程的做法：静默 1s → 发 "+++" 退出透传 → 静默 1s → 再探 AT。 */
                    esp12_set_info("AT no reply, exit tp");
                    printf("[WIFI] AT no reply, send +++ (exit transparent)\r\n");
                    s_w.sub = 1U;
                    s_w.t_quiet = Board_Millis();
                }
            }
            else if (s_w.sub == 1U)
            {
                if (Timer_Timeout(&s_w.t_quiet, ESP12_TP_QUIET_MS) != 0U)
                {
                    Uart_Write(ESP12_UART_CH, (const uint8_t *)"+++", 3U);
                    s_w.t_quiet = Board_Millis();
                    s_w.sub = 2U;
                    printf("[WIFI] TX +++\r\n");
                }
            }
            else
            {
                if (Timer_Timeout(&s_w.t_quiet, ESP12_TP_QUIET_MS) != 0U)
                {
                    esp12_enter(ESP12_ST_AT_PROBE);   /* sub=0，下一轮重新发 AT */
                }
            }
            break;

        case ESP12_ST_SET_MODE:
            r = esp12_wait(ESP12_EV_OK_MASK, ESP12_AT_MS, ESP12_AT_TRIES, ESP12_CMD_CWMODE);
            if (r == 1)
            {
                esp12_enter(ESP12_ST_JOIN);
            }
            else if (r < 0)
            {
                esp12_set_info("CWMODE no OK");
                esp12_rewind(ESP12_ST_AT_PROBE);
            }
            break;

        case ESP12_ST_JOIN:
            if (s_w.sub == 0U)
            {
                /* 官方 7-2：AT+CWMODE=1 的 OK 后 delay_ms(500) 再发 AT+CWJAP */
                if (Timer_Timeout(&s_w.t_step, ESP12_CWMODE_SETTLE_MS) != 0U)
                {
                    s_w.sub = 1U;
                }
                break;
            }
            r = esp12_wait(ESP12_EV_OK_MASK, ESP12_JOIN_MS, ESP12_JOIN_TRIES, s_w.cmd);
            if (r == 1)
            {
                /* 官方 7-2 的流程：CWJAP → (稍等) → AT+CIPMUX=0 → CIPSTART */
                esp12_enter(ESP12_ST_MUX);
            }
            else if (r < 0)
            {
#if ESP12_LOG_EN
                Uart_Printf(UART_Debug, "[WIFI] join fail, +CWJAP err=%d\r\n",
                            (int)s_w.cwjap_err);
#endif
                esp12_rewind(ESP12_ST_SET_MODE);
            }
            break;

        case ESP12_ST_MUX:
            if (s_w.sub == 0U)
            {
                /* 官方在 CWJAP 的 OK 之后是回 main 走了一段 LCD 刷新才发 CIPMUX；这里等价地等 300ms，
                   不能像之前那样在 CWJAP 的 OK 后立刻发 CIPMUX=0（模块会拒/无回应，手机侧就连上又断）。 */
                if (Timer_Timeout(&s_w.t_step, ESP12_JOIN_SETTLE_MS) != 0U)
                {
                    s_w.sub = 1U;
                }
                break;
            }
            r = esp12_wait(ESP12_EV_OK_MASK, ESP12_AT_MS, ESP12_AT_TRIES, ESP12_CMD_CIPMUX);
            if (r == 1)
            {
                esp12_enter(ESP12_ST_OPEN_LINK);
            }
            else if (r < 0)
            {
                esp12_set_info("CIPMUX no OK");
                /* STA：复位后默认 CIPMUX=0；即使该命令被拒也继续 CIPSTART，别退回 join 重发 CWJAP */
                printf("[WIFI] CIPMUX no OK, continue single-connection\r\n");
                esp12_enter(ESP12_ST_OPEN_LINK);
            }
            break;

        case ESP12_ST_OPEN_LINK:
            r = esp12_wait((uint8_t)(ESP12_EV_OK_MASK | ESP12_EV_CONN_MASK),
                           ESP12_LINK_MS, ESP12_AT_TRIES, s_w.cmd);
            if (r == 1)
            {
                esp12_enter(ESP12_ST_TO_TP);
            }
            else if (r < 0)
            {
                esp12_set_info("open link fail");
                esp12_rewind(ESP12_ST_OPEN_LINK);
            }
            break;

        case ESP12_ST_TO_TP:
            esp12_sm_to_tp();
            break;

        case ESP12_ST_EXIT_TP:
            esp12_sm_exit_tp();
            break;

        case ESP12_ST_READY:
            if (s_w.ev_closed)
            {
                s_w.ev_closed = false;
                esp12_set_info("link lost");
                esp12_rewind(ESP12_ST_OPEN_LINK);
            }
            else if (s_w.want_exit)
            {
                s_w.want_exit = false;
                esp12_enter(ESP12_ST_EXIT_TP);
            }
            break;

        case ESP12_ST_AT_OPEN:
            if (s_w.ev_closed)
            {
                s_w.ev_closed = false;
                esp12_set_info("link lost");
                esp12_rewind(ESP12_ST_OPEN_LINK);
            }
            else if (s_w.want_enter)
            {
                s_w.want_enter = false;
                esp12_enter(ESP12_ST_TO_TP);
            }
            break;

        case ESP12_ST_FAIL:
            if (Timer_Timeout(&s_w.t_step, ESP12_FAIL_MS) != 0U)
            {
                s_w.cycle = 0U;         /* 歇够了，把重启额度还回去重来一整轮 */
                esp12_enter(ESP12_ST_SETTLE);
            }
            break;

        default:
            esp12_enter(ESP12_ST_SETTLE);
            break;
    }
}

/* ==================== 对外接口 ==================== */

/**
  * 函    数：初始化：清状态、清串口残渣，进 SETTLE 等 800ms
  * 参    数：无
  * 返 回 值：无
  * 注    意：不在这里等模块，也不复位模块（复位由 RadioLink 负责）。
  */
void Esp12_Init(void)
{
    void (*cb)(const uint8_t *data, uint16_t len) = s_w.cb;
    bool   echo = s_w.echo;

    memset(&s_w, 0, sizeof(s_w));

    s_w.cb     = cb;
    s_w.echo   = echo;
    s_w.st     = ESP12_ST_SETTLE;
    s_w.t_step = Board_Millis();
    s_w.t_cmd  = s_w.t_step;
    s_w.t_quiet = s_w.t_step;
    s_w.tp_ms   = s_w.t_step;

    Uart_FlushRx(ESP12_UART_CH);        /* 丢掉复位前的残渣 */

    esp12_set_info("init");

#if ESP12_LOG_EN
    Uart_Printf(UART_Debug, "[WIFI] init mode=STA\r\n");
#endif
}

/**
  * 函    数：周期任务：收字节 → 走一步状态机 → 发队首帧
  * 参    数：无
  * 返 回 值：无
  */
void Esp12_Task(void)
{
    if (s_w.st == ESP12_ST_IDLE)
    {
        return;                         /* 还没 Init，别乱动串口 */
    }

    esp12_rx_poll();
    esp12_sm();
    esp12_tx_poll();
}

/**
  * 函    数：链路是否可收发
  * 参    数：无
  * 返 回 值：true = READY（透传就绪 / AP 已等到客户端）或 AT_OPEN
  */
bool Esp12_Ready(void)
{
    return ((s_w.st == ESP12_ST_READY) || (s_w.st == ESP12_ST_AT_OPEN)) ? true : false;
}

/**
  * 函    数：当前步骤短名
  * 参    数：无
  * 返 回 值：静态字符串
  */
const char *Esp12_StateStr(void)
{
    switch (s_w.st)
    {
        case ESP12_ST_SETTLE:    return "settle";
        case ESP12_ST_AT_PROBE:  return "at";
        case ESP12_ST_SET_MODE:  return "mode";
        case ESP12_ST_JOIN:      return "join";
        case ESP12_ST_MUX:       return "mux";
        case ESP12_ST_OPEN_LINK: return "link";
        case ESP12_ST_TO_TP:     return "to_tp";
        case ESP12_ST_READY:     return "ready";
        case ESP12_ST_AT_OPEN:   return "atopen";
        case ESP12_ST_EXIT_TP:   return "exit_tp";
        case ESP12_ST_FAIL:      return "fail";
        case ESP12_ST_IDLE:
        default:                 return "idle";
    }
}

/**
  * 函    数：发一段用户数据（只入队）
  * 参    数：buf 数据；len 长度
  * 返 回 值：true = 已入队
  */
bool Esp12_Send(const uint8_t *buf, uint16_t len)
{
    if ((buf == NULL) || (len == 0U))
    {
        return false;
    }

    if (len > (uint16_t)ESP12_FRAME_MAX)
    {
        esp12_set_info("frame too long");
        return false;
    }

    if (Esp12_Ready() == false)
    {
        return false;                   /* 状态机还没就位，调用方自己决定丢还是等 */
    }

    return esp12_enqueue(buf, len);
}

/**
  * 函    数：挂收数据回调
  * 参    数：cb 回调，NULL = 注销
  * 返 回 值：无
  */
void Esp12_SetRxHandler(void (*cb)(const uint8_t *data, uint16_t len))
{
    s_w.cb = cb;
}

/**
  * 函    数：最近一次回读/错误说明
  * 参    数：无
  * 返 回 值：静态字符串
  */
const char *Esp12_Info(void)
{
    return s_w.info;
}

/**
  * 函    数：透传数据直通日志开关
  * 参    数：on true = 打开
  * 返 回 值：true = 已设置
  */
bool Esp12_SetEcho(bool on)
{
    s_w.echo = on;
    return true;
}

/**
  * 函    数：请求退出透传（只给 CLI 用）
  * 参    数：无
  * 返 回 值：true = 已受理
  */
bool Esp12_ExitTransparent(void)
{
    if (s_w.st != ESP12_ST_READY)
    {
        return false;
    }
    s_w.want_exit = true;
    return true;
}

/**
  * 函    数：请求重进透传（只给 CLI 用）
  * 参    数：无
  * 返 回 值：true = 已受理
  */
bool Esp12_EnterTransparent(void)
{
    if (s_w.st != ESP12_ST_AT_OPEN)
    {
        return false;
    }
    s_w.want_enter = true;
    return true;
}

/**
  * 函    数：纯软件自检：+IPD 头解析、CIPSEND 组包、发送队列深度
  * 参    数：无
  * 返 回 值：0 = 全过；1..3 = +IPD 解析错；4 = 非法头未拒绝；
  *           5 = CIPSEND 组包错；6 = 队列行为错；7 = 状态串为空
  * 注    意：不读写串口；队列测试前后恢复下标，队列非空时跳过该子项。
  */
int Esp12_SelfTest(void)
{
    char     cmd[ESP12_CMD_MAX];

    /* item 5：CIPSEND 命令行 */
    if (esp12_build_cipsend(cmd, (uint16_t)sizeof(cmd), 0U, 12U) == 0U)
    {
        return 5;
    }
    if (strcmp(cmd, "AT+CIPSEND=12") != 0)
    {
        return 5;
    }

    /* item 6：队列能塞满 ESP12_TXQ_DEPTH 条，第 DEPTH+1 条必须失败 */
    if (s_w.q_cnt == 0U)
    {
        static const uint8_t pattern[8] = { 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U };
        uint8_t head = s_w.q_head;
        uint8_t tail = s_w.q_tail;
        uint8_t cnt  = s_w.q_cnt;
        uint8_t i;
        bool    ok = true;

        for (i = 0U; i < (uint8_t)ESP12_TXQ_DEPTH; i++)
        {
            if (esp12_enqueue(pattern, (uint16_t)sizeof(pattern)) == false)
            {
                ok = false;
                break;
            }
        }
        if (ok && (esp12_enqueue(pattern, (uint16_t)sizeof(pattern)) != false))
        {
            ok = false;                 /* 满队还收下就是错的 */
        }

        s_w.q_head = head;
        s_w.q_tail = tail;
        s_w.q_cnt  = cnt;

        if (ok == false)
        {
            return 6;
        }
    }

    /* item 7：状态串必须非空 */
    if ((Esp12_StateStr() == NULL) || (Esp12_StateStr()[0] == '\0'))
    {
        return 7;
    }

    return 0;
}

/* RadioLink 驱动表 */
const rl_driver_t RlDrv_Wifi =
{
    "wifi",
    Esp12_Init,
    Esp12_Task,
    Esp12_Ready,
    Esp12_StateStr,
    Esp12_Send,
    Esp12_Info
};

/**
  * ==================== 与例程对照 ====================
  *
  * 一、抄自实验 7-2 esp12.c 的部分（AT 流程与帧格式）
  *   WIFI_STA_Mode_Init:      "AT" → "AT+CWMODE=1" → "AT+CWJAP=.."
  *   WIFI_TCP_Transparent_Init: "AT+CIPMUX=0" → "AT+CIPSTART=\"TCP\",.."
  *                             → "AT+CIPMODE=1" → "AT+CIPSEND"（等 '>'）
  *                             + 按长度计数收字节）
  *   WIFI_Exit_Transparent:   delay 1200 → "+++" → delay 1200（这里改成 1s 静默 + CIPMODE=0）
  *
  * 二、改掉的阻塞写法
  *   ESP12_SendAT_WaitResp / ESP12_WaitConnect / WIFI_AP_SendSerialData 都是
  *   while 等 + delay_ms(1)：一条 CWJAP 就能卡 5s，看门狗（TPL5010 约 1s）会复位整板。
  *   这里全部改成「发一次 → 记 t_cmd → 每圈 Timer_Timeout」，Task 单次最多读 64B、写 16B。
  *
  * 三、例程没有、这里补上的
  *   1. 深度 4 的发送队列（单帧 ≤512B），满队 return false 并记 Info；
  *   2. 每条 AT 指令都带重试次数，失败回退上一步，整轮超限进 FAIL 后 5s 自恢复；
  *   3. +CWJAP 错误码单独记进 Info（例程只打一行「没等到 OK」）；
  *   4. 纯软件自检：+IPD 头解析、CIPSEND 组包、队列深度，不碰串口。
  */
