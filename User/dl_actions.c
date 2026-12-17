/* 手写自定义下行命令 handler 的执行文件（生成器不会覆盖已有内容）。
 *
 * 在 VET6 配置生成器里给某个命令选择「手写 handler」并保存后：
 *   - dl_gen.h 里会生成函数声明；
 *   - dl_gen.c 的命令表会引用该函数；
 *   - 在本文件里按同样的函数名补上实现即可。
 *
 * 例：bool DlCmd_fan(const json_cmd_t *cmd, const char *raw_json)
 *     { (void)cmd; (void)raw_json; return true; }
 * 扩展字段：Json_GetString(raw_json, "speed", buf, sizeof(buf));
 * 预设值：dl_gen.h 的 DL_<命令>_PRESET_<KEY> 宏（都是字符串）。
 * 注意：本文件只在不存在时创建；之后生成器不会覆盖它。 */
#include "dl_custom.h"
#include "dl_gen.h"
#include <stdio.h>
#include <string.h>
