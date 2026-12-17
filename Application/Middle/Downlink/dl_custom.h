/**
  * 自定义下行命令的描述表接口（2026-12-17）
  *
  * 表 g_dl_cmds[] 由 tools/config_editor 根据 User/dl_custom.json 生成到 User/dl_gen.c；
  * 本模块只负责查表和调用自定义 handler。
  * 内置 buzzer/led/com0/motor 的业务实现在 User/role.c（表里的 handler 为 NULL）。
  *
  * 手写 handler 的函数签名必须一致：
  *   bool DlCmd_xxx(const json_cmd_t *cmd, const char *raw_json);
  * 返回 true = 已接受执行，false = 未执行/失败。
  */
#ifndef __DL_CUSTOM_H
#define __DL_CUSTOM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>    /* NULL */
#include "json_util.h"

typedef bool (*dl_custom_handler_t)(const json_cmd_t *cmd, const char *raw_json);

typedef struct
{
    const char *cmd;              /* 命令名字符串，如 "buzzer" */
    const char *default_target;   /* 报文未带 target 时的默认目标；"" = 用 DL_DEFAULT_TARGET */
    dl_custom_handler_t handler;  /* NULL = 内置命令，由 role.c 处理 */
} dl_cmd_desc_t;

extern const dl_cmd_desc_t g_dl_cmds[];
extern const uint8_t g_dl_cmd_count;

/* 查找命令描述；未配置返回 NULL */
const dl_cmd_desc_t *DlCustom_Find(const char *cmd);
/* 未带 target 时该命令实际使用的默认目标（永不返回 NULL） */
const char *DlCustom_DefaultTarget(const char *cmd);
/* 调用自定义 handler；内置命令或没有 handler 时返回 false */
bool DlCustom_Dispatch(const json_cmd_t *cmd, const char *raw_json);

#endif /* __DL_CUSTOM_H */
