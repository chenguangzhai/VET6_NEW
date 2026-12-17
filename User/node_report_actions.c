/* 手写节点上报字段的取值函数（生成器不会覆盖已有内容）。
 *
 * source=custom 的字段在这里实现：把当前值写进 out，返回 true；
 * 取不到值返回 false，固件会用字段的 default 值。
 *
 * 例：bool NodeReport_custom1(char *out, uint16_t cap)
 *     { snprintf(out, cap, "%s", "42"); return true; }
 * 注意：本文件只在不存在时创建；之后生成器不会覆盖它。 */
#include "node_report_gen.h"
#include <stdio.h>

bool NodeReport_custom1(char *out, uint16_t cap)
{
    (void)cap;
    snprintf(out, cap, "TODO");
    return false;   /* TODO: 手填实际取值；返回 false 时用配置里的默认值 */
}
