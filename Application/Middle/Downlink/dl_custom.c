/**
  * 自定义下行命令查表 + 自定义 handler 分发
  */
#include "dl_custom.h"
#include "dl_gen.h"

#include <string.h>

/**
  * 函    数：按命令名查生成出来的命令表
  * 参    数：cmd 命令字符串
  * 返 回 值：描述项指针；没有返回 NULL
  */
const dl_cmd_desc_t *DlCustom_Find(const char *cmd)
{
    uint8_t i;

    if (cmd == NULL)
    {
        return NULL;
    }
    for (i = 0U; i < g_dl_cmd_count; i++)
    {
        if ((g_dl_cmds[i].cmd != NULL) && (strcmp(g_dl_cmds[i].cmd, cmd) == 0))
        {
            return &g_dl_cmds[i];
        }
    }
    return NULL;
}

/**
  * 函    数：取该命令的默认目标：命令自己配了就用它，否则用全局默认
  * 参    数：cmd 命令字符串
  * 返 回 值：目标字符串 gw / n1 / n2 / all；命令未知时返回全局 DL_DEFAULT_TARGET
  */
const char *DlCustom_DefaultTarget(const char *cmd)
{
    const dl_cmd_desc_t *d = DlCustom_Find(cmd);

    if ((d != NULL) && (d->default_target != NULL) && (d->default_target[0] != '\0'))
    {
        return d->default_target;
    }
    return DL_DEFAULT_TARGET;
}

/**
  * 函    数：调用自定义命令的手写 handler
  * 参    数：cmd 已解析的命令；raw_json 原始下行 JSON（供 handler 读扩展字段）
  * 返 回 值：true = handler 已接受执行；false = 命令是内置/未知或 handler 失败
  * 注    意：内置命令的 handler 在生成表里为 NULL，由 User/role.c 自行处理。
  */
bool DlCustom_Dispatch(const json_cmd_t *cmd, const char *raw_json)
{
    const dl_cmd_desc_t *d;

    if (cmd == NULL)
    {
        return false;
    }
    d = DlCustom_Find(cmd->cmd);
    if ((d == NULL) || (d->handler == NULL))
    {
        return false;
    }
    return d->handler(cmd, raw_json);
}
