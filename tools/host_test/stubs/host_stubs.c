/* 桌面编译 json_util.c / modbus_rtu.c 所需的最小链接桩。 */
#include <stdarg.h>
#include <stdio.h>

#include "uart_app.h"
#include "rs485_bus.h"
#include "radiolink.h"

uint32_t Board_Millis(void)
{
    static uint32_t tick;

    tick++;
    return tick;
}

uint8_t Timer_Expired(uint32_t *last, uint32_t period)
{
    (void)last;
    (void)period;
    return 0U;
}

uint8_t Timer_Timeout(uint32_t *last, uint32_t timeout)
{
    (void)last;
    (void)timeout;
    return 0U;
}

bool RadioLink_Ready(rl_mod_t mod)
{
    (void)mod;
    return false;
}

bool RadioLink_Send(rl_mod_t mod, const uint8_t *buf, uint16_t len)
{
    (void)mod;
    (void)buf;
    (void)len;
    return false;
}

void Uart_Printf(uart_ch_t ch, const char *format, ...)
{
    va_list ap;

    (void)ch;
    va_start(ap, format);
    (void)vprintf(format, ap);
    va_end(ap);
}

void Rs485Bus_Init(void) { }
void Rs485Bus_Poll(void) { }
bool Rs485Bus_Acquire(rs485_owner_t owner) { (void)owner; return false; }
void Rs485Bus_Release(rs485_owner_t owner) { (void)owner; }
rs485_owner_t Rs485Bus_Owner(void) { return RS485_OWNER_NONE; }
bool Rs485Bus_IsFree(void) { return true; }
bool Rs485Bus_Send(const uint8_t *tx, uint16_t len, uint16_t timeout_ms)
{
    (void)tx; (void)len; (void)timeout_ms;
    return false;
}
int16_t Rs485Bus_TakeResponse(uint8_t *buf, uint16_t cap)
{
    (void)buf; (void)cap;
    return RS485_RX_TIMEOUT;
}
bool Rs485Bus_Waiting(void) { return false; }
uint32_t Rs485Bus_DroppedEcho(void) { return 0U; }
uint32_t Rs485Bus_Overflow(void) { return 0U; }
