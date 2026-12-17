/**
  * 云平台 payload 适配层（上行组包 / 状态回传 / 下行解析）
  *
  * 目的：把“业务数据”和“上云 JSON 格式”解耦。role.c 只调用本层，不直接拼协议；
  *       4G(EC600M) 与 WiFi(ESP-12F) 两个传输层共用本层输出，改格式会自动同时生效。
  * 换协议：改本文件 + User/CompetitionConfig.h 的 CLOUD_PAYLOAD_MODE（或加一个模式分支）。
 *   MODE 0（默认）官方实验13 属性数组：[{"id":"Temp","value":"25.2"},...]
 *   MODE 1 旧自建网页 Tools/Web/index.html 的扁平格式：{"device_id":1,"temp":25.2,...}
 *   MODE 2 VET6 配置生成器自定义上行（User/uplink_gen.h/.c 字段表）
  */
#ifndef __CLOUD_PAYLOAD_H
#define __CLOUD_PAYLOAD_H

#include <stdint.h>
#include <stdbool.h>
#include "json_util.h"

/**
  * 函    数：组“节点数据上行”payload
  * 参    数：items 节点 JSON 原文数组；n 条数；buf/cap 输出（建议 JSON_BUF_GATEWAY）
  * 返 回 值：写入长度（不含 NUL）；0 = 无可上报数据/缓冲不够
  */
uint16_t CloudPayload_BuildUplink(const char *const *items, uint8_t n,
                                  char *buf, uint16_t cap);

/**
  * 函    数：组“下行执行后的状态回传”payload
  * 参    数：id 属性名（led/com0 等）；value 数值；buf/cap 输出
  * 返 回 值：写入长度；0 = 失败
  */
uint16_t CloudPayload_BuildState(const char *id, unsigned value,
                                 char *buf, uint16_t cap);

/**
  * 函    数：解析平台下行命令（led / com0 / motor）
  * 参    数：json 下行；led/com0/motor 输出（可 NULL）；cap 每个输出缓冲大小
  * 返 回 值：true = 至少识别一个字段
  */
bool CloudPayload_ParseDownlink(const char *json, char *led, char *com0,
                                char *motor, uint16_t cap);

/**
  * 函    数：解析自定义命令 {"cmd":"...","value":"...","target":"..."}
  * 参    数：json 下行；out 输出 cmd/value/target（target 缺省为空串）
  * 返 回 值：true = 合法命令
  */
bool CloudPayload_ParseCommand(const char *json, json_cmd_t *out);

/**
  * 函    数：组自定义命令（网关转发给节点时用）
  * 参    数：cmd/value/target；buf/cap 输出
  * 返 回 值：写入长度；0 = 失败
  */
uint16_t CloudPayload_BuildCommand(const char *cmd, const char *value,
                                   const char *target, char *buf, uint16_t cap);

/**
  * 函    数：当前 payload 模式短名（调试用）
  * 参    数：无
  * 返 回 值：静态字符串
  */
const char *CloudPayload_ModeName(void);

#endif /* __CLOUD_PAYLOAD_H */
