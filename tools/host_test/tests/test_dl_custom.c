/**
  * 宿主测试：配置生成器产出的命令表与 dl_custom 查表/默认目标接口
  */
#include <stdio.h>
#include <string.h>

#include "dl_custom.h"
#include "dl_gen.h"
#include "test_util.h"

int main(void)
{
    const dl_cmd_desc_t *d;
    json_cmd_t cmd;
    const char *t;

    memset(&cmd, 0, sizeof(cmd));
    d = DlCustom_Find(DL_CMD_BUZZER);
    CHECK(d != NULL);
    CHECK_STR_EQ(DlCustom_DefaultTarget(DL_CMD_BUZZER)[0] != '\0' ? "ok" : "bad", "ok");

    /* 默认配置下 buzzer 是内置项，handler 为 NULL，Dispatch 返回 false（由 role.c 处理） */
    CHECK(DlCustom_Dispatch(&cmd, "{}") == false);
    CHECK(DlCustom_Find("no_such_command") == NULL);

    t = DlCustom_DefaultTarget("no_such_command");
    CHECK_STR_EQ(t, DL_DEFAULT_TARGET);

    TEST_REPORT("test_dl_custom");
}
