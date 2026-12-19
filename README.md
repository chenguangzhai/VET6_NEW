# VET6 标准外设库工程

基于 2026 版 VET6 多网融合智能节点，把原 `VET6_Project`（CubeMX + HAL）的
BSP/Middle/App 功能迁移到 **STM32F10x Standard Peripheral Library（SPL）+ Keil uVision5**。
业务逻辑、协议含义和引脚映射沿用原 HAL 工程及官方实验 13；外设初始化、串口、
ADC/DMA、PWM、CAN 和板级 GPIO 已全部改成标准外设库实现。

## 1. 环境与打开方式

- 器件：`STM32F103VET6`（512 KB Flash / 64 KB RAM）
- 工具链：Keil MDK 5.24a，ARM Compiler 5.06 update 5（ARMCC）
- 工程：`VET6_StdPeriph.uvprojx`
- 目标：`VET6_StdPeriph`
- 输出：`Objects/VET6_StdPeriph.axf`、`Objects/VET6_StdPeriph.hex`

项目已经设置：

```text
--c99
--multibyte_chars --locale=english
STM32F10X_HD,USE_STDPERIPH_DRIVER
```

后两个源码选项用于让 ARMCC5 正确读取 UTF-8 中文注释/日志；删掉会把中文日志当成
非法多字节字符。

## 2. 目录

```text
Start/          官方 CMSIS、启动文件
Library/        标准外设库；只把实际用到的 8 个 .c 加进 Keil 工程
System/         SysTick 1ms 节拍与按键节拍
Config/         引脚/串口等硬件配置集中定义
Application/
  App/          CLI 命令台（业务逻辑已放到 User/role.c）
  BSP/          板级和外设驱动（一个模块一对 .c/.h）
  Middle/       Modbus、LoRa、4G、JSON、WiFi/BLE/ZigBee/NB 协议栈
User/           main.c、CompetitionConfig.h（比赛现场配置总表）、role.c/.h（三角色业务逻辑）、
                stm32f10x_it.c、system_stm32f10x.c
tools/          config_editor（配置网页表单）/ host_test（宿主测试）/ wifi_bridge（MQTT 探针）
ThirdParty/     cJSON
```

`Application/BSP/LCD/` 下还有 `LCD_Data.c/.h`（从参考工程移植并修复的 LCD_Printf 字库，见第 7 节）。

`Config/board_config.h` 是引脚唯一入口。板载外设默认全量初始化（VET6 比赛板）；本节点没接的外设用
`CompetitionConfig.h` 的 `BOARD_HAS_*` 开关关掉（见 5.4）——不要再手改 main.c。
`Application/BSP/Board/board.c` 负责输出有效电平、毫秒超时、DWT 短延时和喂狗。

## 3. 初始化和主循环

`User/main.c` 按 2024 示例工程的写法组织：每一行调用上面都有一条中文注释，按
“系统与串口 → 板载外设 → ADC → 当前角色 → CLI → 主循环”的顺序往下读即可。
初始化和主循环调用的骨架如下（实际文件里每条调用都有说明）：

```c
NVIC_PriorityGroupConfig(NVIC_PriorityGroup_2);
SysTick_Init();
Board_InitPins();
Uart_Init();

PwmLight_Init();  W25Q16_Init();  I2C2_Init();  RX8010_Init();  LCD_Init();
Touch_Init();  CAN_BusInit();  Buzzer_Init();  RC522_Init();
Adc_HwInit();  RadioLink_Init();  Role_Init();  Cli_Init();

while (1) {
    Led_Heartbeat_Task();
    Role_Task();
    RadioLink_Task();
    RC522_Task(); Touch_Task(); Buzzer_Task(); Cli_Task();
    Board_Watchdog_Feed();
}
```

`Role_Init()` / `Role_Task()` 里具体做哪些事（采集、Modbus、LoRa、4G 等）写在
`User/role.c`；main.c 中对应调用处也列出了三个角色各自的分工。

串口改成了**五路统一中断接收 + 环形缓冲**，不再为每个 USART 单独写一套初始化；
`stm32f10x_it.c` 的五个 IRQ 入口只调用 `Uart_IrqHandler()`。ADC 是三通道连续扫描 +
DMA1_Channel1 循环；TIM2_CH1 是 PWM2 调光；TIM2 不再兼做按键 1ms 时基，按键改由
SysTick 推动。

## 4. 比赛现场配置总表：User/CompetitionConfig.h

比赛要改的东西统一放在 `User/CompetitionConfig.h`，驱动头文件不再各自保存一份默认值：

| 分组 | 宏 | 用途 |
|---|---|---|
| 角色 | `APP_ROLE_NODE1` / `APP_ROLE_NODE2` / `APP_ROLE_GATEWAY` | 三选一，只能一个为 1 |
| 槽位 USART3 | `LINK_USE_ZIGBEE` | 0=LoRa，1=ZigBee |
| 槽位 USART2 | `LINK_USE_BLE` | 1=**蓝牙主从备用演示**（RC6621A；GATEWAY=主机，NODE1/NODE2=从机；不跑正式业务；此时 `CLOUD_VIA_WIFI` 必须为 0，或 WiFi 已被 `BOARD_HAS_WIFI=0` 屏蔽，否则 #error）；0=不用蓝牙 |
| 槽位 UART4 | `LINK_USE_NB` | 1=UART4 给 NB-IoT BC260Y（**备用云出口**：`CLOUD_VIA_WIFI=0` 时网关自动上云改走 NB）；0=4G EC600M（默认）。NB 与 4G 互斥 |
| 4G MQTT | `CELL_MQTT_HOST/PORT/CLIENT_ID/USER/PASS/PUB_TOPIC/SUB_TOPIC` | 服务器、账号/设备名、上下行 Topic |
| LoRa | `LORA_NETWORK_ID` | 24 位网络 ID，节点与网关一致 |
| 云出口 | `CLOUD_VIA_WIFI` | 优先级 WiFi > NB > 4G：1=WiFi ESP-12F；0 时若 `LINK_USE_NB=1`→NB-IoT 备用，否则 4G EC600M。三条路发同一份 payload、同一 broker/topic |
| 上云格式 | `CLOUD_PAYLOAD_MODE` | 0=官方实验13 属性数组（默认）；1=旧网页扁平格式；2=配置生成器自定义上行。协议适配层在 `Application/Middle/CloudPayload/cloud_payload.c` |
| WiFi（STA） | `ESP12_STA_SSID/PWD`、`ESP12_TCP_SERVER_IP/PORT` | 热点名/密码、TCP 地址（AP 已从驱动删除，只剩 STA） |
| 调试 | `WIFI_AT_PASSTHROUGH` | 1=USART1↔USART2 串口 AT 透传桥（官方实验 7-1 口径），跳过业务；默认 0 |
| 板载外设 / 屏蔽 | `BOARD_HAS_FLASH` / `BOARD_HAS_RTC` / `BOARD_HAS_LCD` / `BOARD_HAS_TOUCH` / `BOARD_HAS_CAN` / `BOARD_HAS_BUZZER` / `BOARD_HAS_RC522` / `BOARD_HAS_WIFI` / `BOARD_HAS_4G` | 本节点有没有接这些板载外设：1=有（默认，VET6 板）；0=没接/要屏蔽 → 不初始化、不跑 Task。`BOARD_HAS_WIFI=0`/`BOARD_HAS_4G=0` 即屏蔽对应无线云出口（见 5.4） |
| ZigBee | `ZIGBEE_DEF_DEVTYPE`、`ZIGBEE_DEF_PANID` | 默认设备角色、PANID |
| NB-IoT | `NB_APN`、`NB_MQTT_HOST/PORT/CLIENT_ID/USER/PASS/PUB_TOPIC/SUB_TOPIC` | 备用云出口用；默认值已对齐 4G 的官方平台（同 broker/身份/Topic），APN 按 NB SIM 卡改 |
| 业务 | `ROLE_NODE_REPORT_MS`、`ROLE_MOTOR_REPORT_MS`、`ROLE_GATEWAY_PUB_MS`、`SENSOR_ADDR_AIR`、`RELAY_ADDR`、`SENSOR_POLL_MS`、`RELAY_POLL_MS` | 上报周期、RS485 从站地址和轮询周期 |

模块自身的驱动常量（缓冲区大小、帧间隔、复位脉宽、GPIO 等）仍留在各自驱动/`board_config.h`，
不需要在比赛现场改。业务逻辑函数（`Role_Init`、`Role_Task`、`role_uplink`、`node1_report`、
`node2_report`、`gw_publish`、`Role_ApplyDownlink` 等）都在 `User/role.c`，文件头有函数索引。

## 5. 切换三角色 / 链路

当前 `User/CompetitionConfig.h` 的默认值是 **GATEWAY 网关 + LoRa**
（`APP_ROLE_NODE1=0`、`APP_ROLE_NODE2=0`、`APP_ROLE_GATEWAY=1`、`LINK_USE_ZIGBEE=0`）。
切角色时三个 `APP_ROLE_*` 宏要一起给全（只能一个为 1）；在 Keil 的
`Options for Target -> C/C++ -> Define` 末尾追加（用英文逗号分隔）：

| 目标 | 追加 Define |
|---|---|
| NODE1 采集 + LoRa | `APP_ROLE_NODE1=1,APP_ROLE_NODE2=0,APP_ROLE_GATEWAY=0` |
| NODE2 电机 + LoRa | `APP_ROLE_NODE1=0,APP_ROLE_NODE2=1,APP_ROLE_GATEWAY=0` |
| GATEWAY 网关 + LoRa | `APP_ROLE_NODE1=0,APP_ROLE_NODE2=0,APP_ROLE_GATEWAY=1` |
| NODE1 + ZigBee | `APP_ROLE_NODE1=1,APP_ROLE_NODE2=0,APP_ROLE_GATEWAY=0,LINK_USE_ZIGBEE=1` |
| NODE2 + ZigBee | `APP_ROLE_NODE1=0,APP_ROLE_NODE2=1,APP_ROLE_GATEWAY=0,LINK_USE_ZIGBEE=1` |
| GATEWAY + ZigBee | `APP_ROLE_NODE1=0,APP_ROLE_NODE2=0,APP_ROLE_GATEWAY=1,LINK_USE_ZIGBEE=1` |

也可以直接改 `User/CompetitionConfig.h` 的 `APP_ROLE_*` 三行和 `LINK_USE_ZIGBEE`
（Keil 的 Define 会覆盖这里）。节点和网关的
链路宏必须一致。

> 注意：`tools/build_roles.ps1` 是按旧的“默认 NODE1”写的，当前默认 GATEWAY 时
> 它给 NODE2 变体追加的宏会与 `APP_ROLE_GATEWAY=1` 冲突（#error）。该脚本暂未改；
> 跑六组变体请按上表在 Keil 里改 Define，或复制工程后显式传全三个角色宏。

### 5.0 无线槽位：三组二选一（选择宏都在 CompetitionConfig.h）

| 槽位 | 二选一 | 选择宏 | 选通 / 复位 |
|---|---|---|---|
| USART2 | WiFi ESP-12F / 蓝牙 RC6621A | `CLOUD_VIA_WIFI=1`→WiFi；`LINK_USE_BLE=1`→蓝牙；都为 0→空闲 | PB0；WiFi=PE7、BLE=PE8 |
| USART3 | LoRa 255MESH / ZigBee E18 | `LINK_USE_ZIGBEE`（0=LoRa，1=ZigBee） | PB1 |
| UART4 | 4G EC600M / NB-IoT BC260Y | `LINK_USE_NB`（0=4G，1=NB） | PB2；4G=PE11、NB=PE12 |

- 同一槽位同一时刻只能选一个：`LINK_USE_BLE=1` 与有效 WiFi 同时开会直接 `#error`（蓝牙与 WiFi 共用 USART2；
  `BOARD_HAS_WIFI=0` 屏蔽 WiFi 后不再冲突）。`LINK_USE_NB` 与 `CLOUD_VIA_WIFI` 无关（不同串口）；若 WiFi 有效
  （`CLOUD_VIA_WIFI=1` 且 `BOARD_HAS_WIFI=1`），WiFi 上云优先，NB 不参与自动上云。
- 改完 Rebuild 烧录；实际生效看串口 `link` 的 `cfg`（宏值）与 `effective`（实际 owner）两行。
- 2026-12-17 起两种备用模式：
  - `LINK_USE_NB=1` 且 `CLOUD_VIA_WIFI=0` → **NB-IoT 备用云出口**：网关自动上云改走 NB（见 5.1）；单独用
    `link` / `link send nb` 的单模块测试仍可用。
  - `LINK_USE_BLE=1` → **蓝牙主从备用演示**：只跑官方实验 8-2 等价流程，不启动 LoRa/ZigBee/云等正式业务（见 5.1.2）。

### 5.1 云出口三选一：4G / WiFi / NB（NB 为备用）

网关上云（`role_cloud_ready()` / `role_cloud_send()`，`User/role.c`）只有一份业务出口，优先级 **WiFi > NB > 4G**：

- `CLOUD_VIA_WIFI=1`：ESP-12F WiFi，USART2 STA 透传 + 精简 MQTT 客户端 `Application/Middle/MqttTcp/mqtt_tcp.c`；
- `CLOUD_VIA_WIFI=0` 且 `LINK_USE_NB=1`（NB-IoT 备用云出口）：BC260Y，UART4。`Nb_Init()/Nb_Task()` 由
  `RadioLink_Task()` 推进；`role_cloud_ready()` 看 `RadioLink_Ready(RL_MOD_NB)`，`role_cloud_send()` 调
  `RadioLink_Send(RL_MOD_NB, payload, len)`（内部就是 `Nb_Publish()`）；下行 `+QMTRECV` 经已注册的
  `RadioLink_SetRxHandler(RL_MOD_NB, Role_OnLinkDownlink)` → `Role_ApplyDownlink()`。NB 模式下 `Role_Init()`
  不调 `Cell_Init()`，避免 4G 状态机和 NB 抢 UART4。`LINK_USE_NB` 是编译期固定；**该路径未上板验证**。
- 否则（默认，正式比赛）：EC600M 4G，UART4，`Cell_Publish()`（AT+QMTPUB，`ec600m.c`）。

三条路**共用 `CompetitionConfig.h` 第三节的 `CELL_MQTT_*`**（broker、clientID、账号、上下行 Topic 完全一样；
NB 的 `NB_MQTT_*` 默认值已对齐 `CELL_MQTT_*`，换平台时两组一起改），
payload 也统一（由 `cloud_payload.c` 按 `CLOUD_PAYLOAD_MODE` 生成，默认**官方实验 13 的 JSON 属性数组**）：
`[{"id":"Temp","value":"25.2"},{"id":"Hum","value":"60.0"},...]`；
状态回传同为数组 `[{"id":"led","value":"50"}]`；下行 `[{"id":"led","value":"50"}]` 经 `Role_ApplyDownlink()` 执行。
即“连上网络之后 4G 和 WiFi 走同一个路径上 MQTT”，只是传输层不同。协议格式见 5.3。

切换：改 `User/CompetitionConfig.h` 的 `CLOUD_VIA_WIFI`（或在 Keil Define 追加 `CLOUD_VIA_WIFI=1`），
Rebuild 烧录。WiFi 上云时 `RadioLink` 的 WiFi 槽自动为 `RL_MOD_WIFI`（`radiolink.h`），
`Role_Init()` 里用 `MqttTcp_Init()`/`MqttTcp_OnRx` 代替 `Cell_Init()`/`Cell_SetDownlink`。

#### 5.1.1 NB-IoT 备用云出口（`LINK_USE_NB=1`，2026-12-17 接入）

1. `CompetitionConfig.h`：`CLOUD_VIA_WIFI=0`、`LINK_USE_NB=1`（`LINK_USE_BLE=0`）；
   确认 `NB_APN` 与 NB SIM 卡运营商匹配（默认 `CMNET`）；`NB_MQTT_*` 默认同 4G 官方平台。
2. 预编译好的完整 VET6 板固件：`build/release/VET6_StdPeriph_GATEWAY_NB.hex`
   （GATEWAY 角色 + 节点仍用 LoRa 默认链路 + `BOARD_HAS_*` 全 1 + `CLOUD_PAYLOAD_MODE=0`）。
3. 串口看：`link` → `uart4: nb state=... ready=yes`；`role` → `[ROLE] nb=...`；
   节点上报后网关应打 `[ROLE] GATEWAY tx [...]`，平台下线应走 `Role_OnLinkDownlink`。
4. 未验证项：BC260Y 的 AT 命令有“待实物核对”注释（`bc260y.c` 文件头），**没有在 VET6 实物 + NB SIM 上测过**；
   现场若 `nb` 一直不 ready，先看 `link`/`bc260y` 的 AT 日志，不要当它已可用。

#### 5.1.2 蓝牙主从备用演示（`LINK_USE_BLE=1`，2026-12-17 接入）

只用于“万一考蓝牙主从/官方实验 8-2”的备用演示，**不是节点数据自动上报链路，也不接 LoRa/ZigBee/云业务**：

- 配置：`LINK_USE_BLE=1`、`CLOUD_VIA_WIFI=0`（或 `BOARD_HAS_WIFI=0` 屏蔽 WiFi；满足 `#error` 检查）；`LINK_USE_NB=0`（建议）；
  角色决定主从：**GATEWAY = 主机**，**NODE1 / NODE2 = 从机**（只用 NODE1 或 NODE2 其中一块；固定 MAC 只能一对一连）。
- 预编译固件：`build/release/VET6_StdPeriph_GATEWAY_BLE_MASTER.hex`（主机）、
  `build/release/VET6_StdPeriph_NODE1_BLE_SLAVE.hex` / `VET6_StdPeriph_NODE2_BLE_SLAVE.hex`（从机，任选一块）。
- 流程（照官方实验 8-2，非阻塞）：从机 `AT+NAME/MAC/CNT_INTERVAL/ADS` → 复位生效 → 等主机；
  主机 `AT+NAME/MAC/CNT_INTERVAL` → 复位生效 → `AT+SCAN=1,10` → 等 5s → `AT+CONNECT=,从机MAC`。
  两条命令的 OK 判定沿用 `Ble_AtCmd()` 的 `Ble_LastReply()`（回复含 `OK` 才算成功，每条最多重试 3 次）。
- 连上后：KEY1（PC3）发 `+LED1 ON`、KEY2（PC13）发 `+LED1 OFF`；对端收到后置/清自己的 LED1（PE13 低有效）。
  串口日志前缀 `[BLE-MS]`（`mode=MASTER/SLAVE`、`config OK -> reset module`、`slave ready (advertising)`、
  `master connected`、`tx/rx +LED1 ...`、`FAIL at ...`）。
- 限制：官方只给 1 主 1 从点对点，本演示沿用同一固定 MAC（从机 `A9:1B:38:9F:49:3D`，主机 `A9:1B:3E:42:A0:FE`），
  **不能同时接 NODE1 + NODE2 两个节点**；不是 LoRa/ZigBee 的替代自动链路；演示模式下 `main` 的 LED1 心跳被跳过
  （`#if !LINK_USE_BLE`），由对端 `+LED1` 命令控制。失败按复位键重来（先查 PB0=1、PE8 复位、USART2 接线）。

### 5.2 串口 AT 透传桥：`WIFI_AT_PASSTHROUGH`

`WIFI_AT_PASSTHROUGH=1` 时，`main()` 在打印 `[SYS]` 后直接进 `UartPassthrough_Task()`：
USART1（PC 串口助手）↔ USART2（ESP-12F）双向逐字节转发（每片 ≤16B，放主循环、不在 ISR 里），
等价官方实验 7-1 的透传；此时**不初始化任何业务/外设/CLI/MQTT**，仅调试 WiFi 模块用。
PC 串口助手 115200 直接发 AT 看原始回应。注意透传模式不调 `RadioLink_Init()`，ESP 不会被硬复位：
若 ESP 还停在之前 MQTT 的 `CIPMODE=1` 透传态看不到 AT 回应，先静默 1s 发 `+++` 退出透传再发 AT。

### 5.3 上云 payload 适配层：以后改协议只改一处

`Application/Middle/CloudPayload/{cloud_payload.c,cloud_payload.h}` 把“业务数据”和“上云 JSON 格式”
解耦：`role.c` 不再直接拼 JSON，只调这三个函数（4G/WiFi 两条传输层共用同一份输出）。

| 函数 | 作用 |
|---|---|
| `CloudPayload_BuildUplink(items,n,buf,cap)` | 把网关缓存的节点 JSON 组为上行 payload |
| `CloudPayload_BuildState(id,value,buf,cap)` | 组下行执行后的状态回传 payload |
| `CloudPayload_ParseDownlink(json,led,com0,motor,cap)` | 解析平台下发命令 |
| `CloudPayload_ParseCommand(json,&cmd)` | 解析自定义命令 `{"cmd","value","target"}` |
| `CloudPayload_BuildCommand(cmd,value,target,buf,cap)` | 组自定义命令（网关转发节点用） |

`CLOUD_PAYLOAD_MODE`（`CompetitionConfig.h`）选格式：
- `0`（默认）：官方实验 13 属性数组 `[{"id":"Temp","value":"25.2"},...]`，状态回传 `[{"id":"led","value":"50"}]`；
- `1`：旧自建网页 `Tools/Web/index.html` 的扁平格式 `{"device_id":1,"temp":25.2,"humi":60.0,"light":520,"smoke":100}`，
  状态回传 `{"led":50}`；下行两种形状都兼容（都走 `Json_ParseDownlink`）。
- `2`：配置生成器自定义上行。页面「自定义上行数据」表单保存到 `User/uplink_custom.json`，生成
  `User/uplink_gen.h/.c`；`Application/Middle/CloudPayload/uplink_custom.c` 按字段表组 `array`（官方属性数组）
  或 `object`（扁平对象）。第一版只映射节点已上报字段，不新增传感器采集；`node=gw` 目前没有纳入周期上行缓存。

**现场真遇到新协议时**：在 `cloud_payload.c` 里加一个 `#elif CLOUD_PAYLOAD_MODE == N` 分支（或改现有分支），
把 `CLOUD_PAYLOAD_MODE` 改成 N，Rebuild 即可；`role.c`、4G、WiFi 传输层都不用动。
如果只是 **broker/Topic/账号** 变：只改 `CELL_MQTT_*`，不用碰适配层。

**2026-12-17 16:xx 自定义上行数据第一版**：VET6 配置生成器新增「自定义上行数据（JSON）」区，
`<input list>` 可手输；配置源字段（`Temp/Hum/ILL/SMOKE/motor`）、输出字段名、类型（`string/number`）、默认值、
节点来源（`any/n1/n2/gw`）。保存到 `User/uplink_custom.json`，生成 `uplink_gen.h/.c` 和 `uplink_web_config.js`；
`server.ps1` 新增 `GET /api/uplinkcfg`、`POST /api/uplinkwrite`（备份/回读/白名单）。固件新增
`Application/Middle/CloudPayload/uplink_custom.c/.h`，`CLOUD_PAYLOAD_MODE=2` 时调用。宿主测试新增
`test_cloud_payload_mode2` 14/14；模式 2 默认生成配置与 mode0 输出逐字节一致。Keil：`CUSTOMUPLINK_DEFAULT_GATEWAY_WIFI`
90544/6772/472/30992、`CUSTOMUPLINK_MODE2_GATEWAY_WIFI` 91180/6880/472/30992，均 0 Error/0 Warning。
**未上板**；切换 MODE=2 前先在配置页确认「启用自定义上行」，保存宏，Rebuild，烧录。

**2026-12-17 20:xx 节点上报字段（蜂鸣器真实状态 / 自定义 handler）**：VET6 配置生成器新增「节点上报字段」区，
保存 `User/node_report.json`，生成 `node_report_gen.h/.c` 与 `node_report_actions.c`（只在不存在时创建，已有手填文件不覆盖）。
字段来源 `buzzer`=内置读 `Buzzer_IsOn()`（buzzer.c 新增，软件维护 On/Off/Toggle/Beep/Task 状态），
`custom`=调用手填 handler 取当前值；字段表按 node=n1/n2/any 过滤。固件新
`Application/Middle/NodeReport/node_report.{c,h}`：`NodeReport_Build()` 在 `Json_BuildSensor()`/`Json_BuildMotor()`
生成的 JSON 上追加字段（不覆盖同名字段）后再 LoRa 上报；`role.c` 的 NODE1/NODE2 上报路径都接入。
网关 `gw_store()` 不用改（buzzer 帧不含 motor，进 NODE1 槽）；`uplink_custom.json` 默认加一行
`buzzer→buzzer`（node=n1），MODE2 也能上云。上行字段默认表加了 buzzer。网页加一张协议字段 `buzzer` 的数据卡片即可显示。
默认 `User/node_report.json` 里 **buzzer 字段默认不启用（enabled=0）**，需要回传时在配置台把它的“启用”改成 1、保存生成、Rebuild 烧录。
Keil（显式 `BOARD_HAS_BUZZER=1`）：`NODERPT_NODE1_BUZZ` 86860/6896/464/29752、
`NODERPT_NODE2_BUZZ` 86144/6900/464/29064、`NODERPT_GATEWAY_WIFI_BUZZ` 90568/6772/472/30992，0/0；
宿主新增 `test_node_report` 8/8。**未上板**；node-report 只在 NODE1/NODE2 执行，网关不需要重烧它（但上行映射要更新）。

#### 5.3.1 自定义下行命令（2026-12-17）

在旧官方属性数组之外，新增统一对象格式（旧格式仍兼容）：

```json
{"cmd":"buzzer","value":"1","target":"n2"}
```

| 字段 | 说明 |
|---|---|
| `cmd` | `buzzer` 蜂鸣器 / `led` 可调灯 / `com0` 继电器 / `motor` 电机 |
| `value` | 字符串（数字也接受）；buzzer `"1"` 响、`"0"` 停；led 0~100；com0 0/1；motor `-1/0/1/2` |
| `target` | `gw` 网关 / `n1` NODE1 / `n2` NODE2 / `all` 三块一起；**不写默认 `gw`** |

- `led`/`com0` 只有网关有，`target` 用 `gw`（或 `all`）；`motor` 用 `n2`（或 `all`）。
- `buzzer`：`gw` 只响网关；`n1/n2` 转发 LoRa（JSON `{"cmd":"buzzer","value":"1","target":"n2"}`），
  两个节点都收到但按 `target` 只有匹配的节点（或 `all`）执行；`all` 网关自己也响并广播。
  蜂鸣器在 PC9、高电平响；`"1"` 的持续时间由配置生成器里的 `onMs` 预设决定：
  `onMs=10000`（默认）用 `Buzzer_Beep(10000,1000,1)` 响 **10 秒自动停**（防断网漏发 `"0"`）；
  `onMs=null`（或留空）则常响，**直到收到 `"0"`** 才停；`"0"` 在任何模式下都立即停。
  三个固件都要 `BOARD_HAS_BUZZER=1`，否则只打印 `buzzer ignored (BOARD_HAS_BUZZER=0)`。
- `NODE1` 增加 `Role_OnLoRaRx()` 的蜂鸣器解析与 ZigBee 接收回调 `node1_zigbee_rx`；`NODE2` 的
  `Role_OnLoRaRx()` 在 motor 之外加 buzzer，motor 缺 target 的旧格式仍认（按 NODE2 处理）。
- 网页 `网页/index (2).html` 的「手动控制」下方新增「自定义下行」面板：目标节点、命令、参数下拉 +
  可编辑 JSON 文本框 + 「发送」/「重新生成」，发到同一个 `/152/ZNWLSXYJPT01/function/get`；
  选择记 `localStorage`（`qh_custom_downlink_v1`）。
- 验证（2026-12-17，未上板）：宿主 `test_json_cmd` 48/48，其余回归全过；
  Keil 显式传 `BOARD_HAS_BUZZER=1`：GATEWAY_WIFI 89932/6688/472/30992、NODE1 85536/6760/464/29592、
  NODE2 84808/6764/464/28904，均 0 Error/0 Warning（产物 `build/release/VET6_StdPeriph_DLCMD_*.hex`）；
  当前默认 `BOARD_HAS_BUZZER=0` 的配置也 0/0（89648/6688/472/30992）。网页脚本 `node --check` 通过且模拟 DOM 测过 JSON 生成。

**2026-12-17 15:xx 配置生成器可编辑自定义下行**（`tools/config_editor/index.html`）：新增「自定义下行协议」区，
所有下拉框是 `<input list>` 可手输。字段名 / 默认目标 / 命令表（命令名、handler、默认目标、允许值、预设值）
保存到 `User/dl_custom.json`，并生成 `User/dl_gen.h`、`User/dl_gen.c`、`User/dl_actions.c`（只在不存在时生成 stub，
不覆盖手写）和 `User/dl_web_config.js`（监控网页的自定义下行面板读它）。固件新增
`Application/Middle/Downlink/dl_custom.c/.h`：`g_dl_cmds[]` 由 `dl_gen.c` 生成；`Json_ParseCommand()` /
`Json_BuildCommand()` 的字段名改用 `DL_FIELD_*` 宏；内置 buzzer/led/com0/motor 名改用 `DL_CMD_*` 宏；
自定义命令由 `DlCustom_Dispatch()` 调 `dl_actions.c` 的手写 handler（`bool DlCmd_xxx(const json_cmd_t*, const char*)`）。
`role.c` 的网关/NODE1/NODE2 下行都先按 target / 每命令默认目标过滤，再按宏走内置或 `dl_custom`。
`server.ps1` 新增 GET `/api/dlcfg`、POST `/api/dlwrite`（限定 User 下 5 个文件，写入前备份/写后回读，`dl_actions.c` 已存在则跳过）。
`BOARD_HAS_BUZZER=1` 下的蜂鸣器响/停值、持续时间来自 `DL_BUZZER_PRESET_*`（字符串宏）：
`DL_BUZZER_PRESET_ONMS` 填毫秒数 = 定时自动停（1~65535，默认 `"10000"`）；填 `"null"` 或空串 = 常响直到 OFF。
Keil 三组重编 0/0：`CUSTOMDL_GATEWAY_WIFI` 90544/6760/472/30992、`NODE1` 86044/6832/464/29592、
`NODE2` 85324/6836/464/28904（产物 `build/release/VET6_StdPeriph_CUSTOMDL_*.hex`）。宿主测试新增 `test_dl_custom` 5/5，
`test_json_cmd` 52/52；配置生成器可用 Node 抽取 JS 测 `dlDefaultConfig→dlBuildFiles`（含自定义 fan/改字段名），
server.ps1 在临时副本上实测 GET/POST、写入备份、跳过 `dl_actions.c`。**本轮未烧板/未做真实浏览器 UI 点测**。

### 5.4 没接的硬件不初始化：`BOARD_HAS_*` 逐项开关 + 自动探测

`User/CompetitionConfig.h` 有一组“本节点有没有接 / 要不要用”的开关（默认全 1 = VET6 比赛板全量；
0 = 没接或屏蔽 → 不初始化它、也不跑对应 Task）：

| 开关 | 对应外设 | 说明 |
|---|---|---|
| `BOARD_HAS_FLASH` | W25Q16（PB12~PB15） | 设 0 完全不碰；=1 读 JEDEC（`FFFFFF`=没接，只打印 not found） |
| `BOARD_HAS_RTC` | RX8010SJ + I2C2（I2C2 上只有 RTC，扫描一并受它控制） | =1 时 I2C 读失败打印 not found |
| `BOARD_HAS_LCD` | ILI9341 LCD | 只能靠开关（写屏，无回读） |
| `BOARD_HAS_TOUCH` | 电阻触摸 | 只能靠开关 |
| `BOARD_HAS_CAN` | CAN1 | 只能靠开关（控制器在 MCU 内） |
| `BOARD_HAS_BUZZER` | PC9 蜂鸣器 | 只能靠开关 |
| `BOARD_HAS_RC522` | MFRC522 | =1 时 `RC522_Init()` 读版本：返回 0 → 不跑 `RC522_Task`（自动跳过） |
| `BOARD_HAS_WIFI` | WiFi 上云（ESP-12F，USART2） | **=0 屏蔽 WiFi**：不初始化 Esp12/MqttTcp、不跑 Task，`RadioLink` USART2 不选 WiFi。屏蔽优先：即使 `CLOUD_VIA_WIFI=1` 也不生效，自动回落 NB/4G |
| `BOARD_HAS_4G` | 4G 上云（EC600M，UART4） | **=0 屏蔽 4G**：不调 `Cell_Init`/不跑 `Cell_Task`，`RL_CFG_4G_NB_SLOT` 变空。没选 NB/WiFi 时网关就无云出口（只缓存/本地或蓝牙演示） |

**屏蔽 WiFi / 4G 的用法（2026-12-17 新增）**
- 屏蔽 WiFi：`BOARD_HAS_WIFI=0` 即可（即使 `CLOUD_VIA_WIFI=1` 也不生效）。自动回落：`LINK_USE_NB=1`→NB；否则 `BOARD_HAS_4G=1`→4G；都没有→无云出口。
- 屏蔽 4G：`BOARD_HAS_4G=0`。仍可用 WiFi（`CLOUD_VIA_WIFI=1` + `BOARD_HAS_WIFI=1`）或 NB（`LINK_USE_NB=1`）。
- 两个都屏蔽：`BOARD_HAS_WIFI=0`、`BOARD_HAS_4G=0`、`LINK_USE_NB=0`（`CLOUD_VIA_WIFI` 设什么都不生效）→ 网关没有云出口，
  `role_cloud_ready()` 返回 false，`gw_publish()` 只缓存并打印 `no cloud path ... hold`；可做纯本地/缓存或蓝牙演示（`LINK_USE_BLE=1`）。
- 屏蔽只是不初始化/不跑该云驱动，不删除源码；驱动 `.c` 仍编进工程（以后要恢复只改回 1）。

**自动探测（开关=1 时仍生效）**
- RC522：`RC522_Init()` 返回 0（没读到版本寄存器）→ `s_rc522_present=0` → 主循环不调 `RC522_Task`。
- 4G EC600M：`AT` 连续 `EC600M_AT_NORESP_MAX`（3 轮）无响应 → 状态 `CELL_ST_ABSENT`（`cell` 命令显示 `ABSENT`），
  **停止 5s 重连循环**；板子复位后重新开始。日志：`[CELL] 连续 3 次 AT 无响应，判为未接 → 停止重试（复位后重来）`。
- W25Q16 / RX8010：初始化失败只打印 not found，之后不再使用。

**无线槽位**：LoRa/ZigBee/NB/BLE 仍由 `LINK_USE_*` / `CLOUD_VIA_WIFI` 决定（“选哪个模块”的开关）；
**WiFi / 4G 例外**：除云出口选择外，还受 `BOARD_HAS_WIFI` / `BOARD_HAS_4G` 屏蔽——0 = 不初始化、不跑、槽位不选它。
**屏蔽优先于云出口选择**：`BOARD_HAS_WIFI=0` 时即使 `CLOUD_VIA_WIFI=1` 也不走 WiFi（自动回落 NB 或 4G，`#error` 不再触发）；两者都没屏蔽时可正常用 4G；`BOARD_HAS_4G=0` 且没选 NB/WiFi → 无云出口（`role_cloud_ready()` 返回 false，只缓存）。LoRa 目前仍是 255MESH 的 `ATWR/ATCI` 驱动
（`[LORA] cfg no reply` 后进“假 ready”）；E22-400T22D 的适配没做（用户说先忽略 LoRa 模块）。

**练手板（只有 WiFi/串口）示例**：板载外设 7 个全 0；`BOARD_HAS_WIFI=1`、`BOARD_HAS_4G=0`；`CLOUD_VIA_WIFI=1`（WiFi 上云）；要 LoRa 槽就设
`RL_CFG_LORA_ZIGBEE_SLOT=RL_MOD_NONE`（可通过 Keil Define）。这样启动只剩 PWM/ADC/RadioLink/Role/CLI 的日志。

### 5.5 配置网页：`tools/config_editor/`（给 `CompetitionConfig.h` + `board_config.h` 的图形界面）

不想手改头文件时：双击 `tools/config_editor/打开配置网页.bat` → 弹出一个黑窗口（本地小服务，**别关**）+ 浏览器自动打开
`http://127.0.0.1:端口/` → 页面**自动读入** `../../User/CompetitionConfig.h` 与 `../../Config/board_config.h`
（按脚本位置相对定位，**不用选文件夹、不用授权**）→ 表单里改（角色三选一、开关/枚举/数字/字符串/十六进制；
**十一节 = 5 个串口波特率，十二节 = LCD 方向（USE_HORIZONTAL）**；实时校验 + 新旧值 diff）→ **「💾 保存到 CompetitionConfig.h」**（顶部工具条）→
服务按文件各自备份 `*.bak-时间戳`、只替换 `#define` 的值（其它字节/注释/换行原样保留）、回读 53 项校验（失败还原）→ 回 Keil Rebuild。
用完关掉黑窗口即停。
- 覆盖 **53 个宏** = `CompetitionConfig.h` 47 个 + `board_config.h` 的 5 个波特率 + `USE_HORIZONTAL` LCD 方向（`BOARD_UART_DEBUG_BAUD` / `4G` / `RS485` /
  `LORA` / `WIFI`，范围 1200~4608000）。`board_config.h` 其余 100 个引脚宏不纳入页面、原样保留。
- 本地小服务 `server.ps1`（PowerShell 5.1，UTF-8 带 BOM）：`TcpListener(127.0.0.1, 随机空闲端口)`；`GET /`、
  `GET /api/read[?f=board]`、`POST /api/write[?f=board]`；相对路径 `$PSScriptRoot\..\..\{User,Config}`——**整个比赛工程换位置都照用**。
- 备用 1：直接浏览器打开 `index.html`（`file://`）→ File System Access API：点「📂 打开 比赛工程 文件夹（读 + 写）」选
  `比赛工程` 根文件夹（含 `User`、`Config`）→ 53 个宏；选一次记住；过期点一次允许 → 保存同样直写（各自备份 + 回读）。
- 备用 2：`读取头文件（只读，可多选 2 个文件）` + 底部「生成 apply_config.bat（备用下载）」→ 双击 bat（下载的 bat 会被 Edge 打
  `ZoneId=4` 受限站点 → Windows 拦；右键属性→解除锁定 或 `Unblock-File` 才可运行）。
- 密码字段（`CELL_MQTT_PASS` / `ESP12_STA_PWD` / `NB_MQTT_PASS`）默认明文显示（右上角「显示口令/密码」默认勾选，取消勾选可遮挡）；
  页面只读取本机 `User/CompetitionConfig.h`，上传 GitHub 的 `index.html` 只有占位符默认值，不含真实热点密码。
- ⚠ 页面/生成物含 SSID / 密码 / MQTT 口令明文 → `.gitignore` 已忽略 `apply_config*.bat`、`*.bak-*`；别提交/外传。
- 以后头文件加了新宏：页面读文件时会列为「未纳入页面（原样保留）」，需在 `index.html` 的 `SCHEMA` 里补上。
- 详见 `tools/config_editor/使用说明.md`。

## 6. 真实引脚（2026 VET6）

| 功能 | 引脚 |
|---|---|
| 调试/CLI | USART1 PA9/PA10，115200 |
| WiFi/BLE | USART2 PA2/PA3，PB0 选通（0 WiFi / 1 BLE） |
| LoRa/ZigBee | USART3 全重映射 PD8/PD9，PB1 选通（0 LoRa / 1 ZigBee） |
| 4G/NB | UART4 PC10/PC11，PB2 选通（0 4G / 1 NB） |
| RS485 | UART5 PC12/PD2，9600 |
| 模拟量 | PC0 光照、PC1 烟雾、PC2 ADC 按键（ADC1_IN10/11/12） |
| 调光 | PA0/TIM2_CH1 |
| LED / 蜂鸣器 | PE13/PE14/PE15 低有效；PC9 高有效 |
| 按键 | KEY1=PC3、KEY2=PC13，下拉，按下为 1；GATEWAY 正式业务里 KEY1 单击→PWM 50%、KEY2 单击→PWM 0% |
| RC522 | PE2=CS、PE3=SCK、PE4=MOSI、PE5=MISO、PE6=RST |
| W25Q16 | PB12=CS、PB13=CLK、PB14=Flash DO→MISO、PB15=Flash DI←MOSI（按原理图芯片端网络名对调，2026-12-19） |
| I2C2（RX8010 等） | PB10=SCL、PB11=SDA |
| LCD / 触摸 | PC6~PC8 + PD10~PD15 |
| CAN1 | PD0=RX、PD1=TX，500 kbps |
| 看门狗 | PA8 / TPL5010 DONE |

## 7. LCD 文字显示：LCD_Printf

`Application/BSP/LCD/` 下除原 `lcd_ili9341.c/.h`（初始化、填充、画点保留不变）外，新增了：

> 2026-12-19：LCD 方向由 `Config/board_config.h` 的 `USE_HORIZONTAL` 选择（0/1 竖屏 240×320，2/3 横屏 320×240；当前默认 `3` = 横屏倒置，四档 MADCTL 同官方 `lcd_init.h`）；`LCD_W`/`LCD_H` 自动跟随。注意触摸校准仍是竖屏口径，转横屏后触摸坐标需另外调。

- `LCD_Data.c/.h`：ASCII 6×12 / 8×16 / 12×24 / 16×32 字模 + UTF-8 中文点阵；
  ASCII 点阵原样来自参考工程 `参考/LCD_Hardware_SPI`。参考文件的汉字部分在 ARMCC5 下
  不能直接编译，而且多个汉字点阵本身是损坏的，因此按同样的行列格式用宋体重新生成了
  参考字库收录的 8 个字（先、密、化、中、景、园、电、子）以及 16×16 的 `。、`；
  这之外的中文显示缺省的“方框 + 问号”图。索引仍为 UTF-8。
- `lcd_ili9341.c/.h` 里的 `LCD_ShowChar` / `LCD_ShowString` / `LCD_ShowIntNum` /
  `LCD_ShowFloatNum` / `LCD_Printf`：从参考工程 `LCD.c` 移植，底层改成当前驱动的
  `lcd_set_window` + `lcd_spi_byte`（软件 SPI），不依赖 TI 的 `DL_SPI`。

### 7.1 接口与参数

| 函数 | 用途 |
|---|---|
| `LCD_ShowChar(x, y, num, fc, bc, sizey, mode)` | 显示单个可见 ASCII 字符（0x20~0x7E） |
| `LCD_ShowString(X, Y, str, fc, bc, sizey, mode)` | 显示字符串，ASCII 与字库内中文可混排 |
| `LCD_ShowIntNum(x, y, num, len, fc, bc, sizey)` | 无符号整数，`len` 为显示宽度（前导补空格） |
| `LCD_ShowFloatNum(x, y, num, len, fc, bc, sizey)` | 固定 2 位小数，`len` 为总位数（不含小数点），如 `len=4` 显示 `12.34` |
| `LCD_Printf(X, Y, fc, bc, FontSize, mode, format, ...)` | printf 风格格式化后显示（内部 256 字节缓冲 + `vsnprintf`） |

| 参数 | 含义 |
|---|---|
| `X` / `Y` | 文字左上角坐标（240×320 竖屏）；超出屏幕的部分自动裁剪，不换行/滚屏 |
| `fc` / `bc` | 前景色 / 背景色（RGB565） |
| `FontSize` / `sizey` | `LCD_6X12` / `LCD_8X16` / `LCD_12X24` / `LCD_16X32` |
| `mode` | `LCD_modeoff`(0) 覆盖背景；`LCD_modeon`(1) 透明叠加（只画前景） |
| `format` | ASCII 格式串（`%d`、`%u`、`%s` 等）；中文可直接写 UTF-8 字面量 |

颜色宏沿用 `LCD_WHITE` / `LCD_BLACK` / `LCD_RED` / `LCD_GREEN` / `LCD_BLUE` / `LCD_YELLOW`，
并补齐参考工程的短名 `WHITE`、`BLACK`、`RED`、`GREEN`、`BLUE`、`YELLOW`、`MAGENTA` 等。

### 7.2 示例

```c
#include "lcd_ili9341.h"
#include "board.h"           /* Board_FmtFixed1 */

int temp = 25;
char temp_str[8];

LCD_FillRect(0, 0, 240, 16, LCD_BLACK);   /* 只清一行，别整屏重绘 */
LCD_Printf(0, 0, LCD_WHITE, LCD_BLACK, LCD_8X16, LCD_modeoff, "Temp:%d", temp);

Board_FmtFixed1(temp_str, sizeof(temp_str), 25.3f);
LCD_Printf(0, 20, LCD_YELLOW, LCD_BLACK, LCD_8X16, LCD_modeoff, "Temp:%sC", temp_str);

LCD_ShowString(0, 40, "初始化中", LCD_WHITE, LCD_BLACK, LCD_16X32, LCD_modeoff);
```

`User/main.c` 和 CLI 目前没有加测试文字；要用时在 `LCD_Init()` 之后自己加调用即可
（调用一次后链接器才会把文字代码和字库链进固件）。

### 7.3 限制

- 软件 SPI 刷字慢：240×320 逐像素发送，只在需要时局部清/局部写，避免主循环频繁整屏重绘；
  注意 TPL5010 看门狗约 1 s，一次大面积刷新可能超时。
- 不要依赖 `%f`：工程链接 microlib，浮点先用 `Board_FmtFixed1()` 转成字符串，再用 `%s` 显示。
- `LCD_Printf` 的缓冲区是 256 字节（在栈上），超长自动截断到 255 字节；不要在中断里调用文字函数。
- 中文只有字库里实际收录的字：6×12 有 先/密/化/中；8×16 额外有 `。、`；12×24 和 16×32 有
  先/密/化/中/景/园/电/子。字库外的字（包括 12×12 的 景/园/电/子）显示缺省“方框 + 问号”。
  （参考工程的 GB2312 分支没有对应字模，本项目只用 UTF-8 索引。）
- 坐标超出屏幕时自动裁剪；负坐标的 `LCD_Printf` 直接不画。
- 引用全部文字接口和字库后，整包 ROM 增加 21008 字节（约 20.5 KB；`LCD_Data.c` 源码 103 KB
  只是文本体积，字库实际约 19 KB），最大角色 GATEWAY 仍只用到约 117 KB ROM / 30.2 KB RAM；
  不调用文字接口时链接器会把文字代码和字库自动裁掉（固件尺寸与改前一致）。

## 8. 当前验证范围

已用本机 Keil 5.24 + ARMCC 5.06u5 做过固件编译/链接：

- 当前默认 `GATEWAY + LoRa`：**0 Error / 0 Warning**，Code/RO/RW/ZI = 91740 / 6676 / 472 / 30464 字节；
- `NODE1 / NODE2 / GATEWAY` × `LoRa / ZigBee` 六种组合（临时工程显式传全三个角色宏），
  全部 **0 Error / 0 Warning**；不引用文字接口时：NODE1 86360/6748/464/30112、NODE2 85716/6752/464/29432、
  GATEWAY 91740/6676/472/30464（LoRa 与 ZigBee 同尺寸）。
  2026-12-15 晚补了 NODE2 的 ZigBee 接收回调（`node2_zigbee_rx` + `RadioLink_SetRxHandler(RL_MOD_ZIGBEE, ...)`），
  ZigBee 模式下网关转发的 `{"cmd":"motor","value":"x"}` 会进入 NODE2 的电机命令解析；NODE2 Code 从 85496 → 85680（+184 B），
  其余五组尺寸不变；随后又修了 RadioLink 开机初始化（配置的非默认模块在补切前 owner 保持 NONE，让 `RadioLink_Select()` 真正
  选通/复位/初始化；WiFi 作为硬件默认槽位时在 `RadioLink_Init()` 直接 `Esp12_Init`），六组各 +36 B
  （NODE1 86324→86360、NODE2 85680→85716、GATEWAY 91704→91740）；
- 临时把全部文字接口和字库都引用上（最坏情况，该次实测在补 ZigBee 回调/RadioLink 修复之前）六组仍全部 **0 Error / 0 Warning**；
  当时最大角色 GATEWAY：Code/RO/RW/ZI = 93772 / 25616 / 472 / 30464 字节
  （ROM 119860 B ≈ 117.1 KB，RAM 30936 B ≈ 30.2 KB，512 KB / 64 KB 内）；后续两次小修复只增加了约 220 B 代码；
- 文字接口另用临时宿主仿真（GPIO 桩解码软件 SPI，还原 240×320 帧缓冲）逐像素验证：
  ASCII 四档字号、中文查表/缺省图、裁剪、叠加模式、整数/两位小数、`LCD_Printf` 多参数与
  255 字节截断，58/58 通过（该仿真脚本未放进本仓库）；
- 协议纯逻辑宿主测试：JSON **80/80**、Modbus **70/70**；
- 六种固件在 `build/release/VET6_StdPeriph_<ROLE>_<LINK>.hex`，最终产物见
  `Objects/VET6_StdPeriph.hex`（默认 GATEWAY + LoRa）。

在 Keil 里按第 5 节切换 Define 后 Rebuild 即可得到其它角色/链路。
跑宿主协议回归（需要 `D:\mingw64\bin\gcc.exe`）：

```powershell
pwsh -File tools\host_test\build_and_run.ps1
```

### 2026-12-16 main 分支移植（WiFi 上云 / STA-only / 透传桥 / 格式统一）

- `GATEWAY + LoRa + CLOUD_VIA_WIFI=0`：0 Error / 0 Warning，Code/RO/RW/ZI = 91020 / 6676 / 472 / 29936；
- `GATEWAY + CLOUD_VIA_WIFI=1`（WiFi 上云版）：0 Error / 0 Warning，89364 / 6676 / 472 / 30992；
- `WIFI_AT_PASSTHROUGH=1`（串口 AT 透传桥）：0 Error / 0 Warning，8500 / 468 / 120 / 6264；
- 宿主 JSON 80/80、Modbus 70/70；
- **上板实测（WiFi 上云版，ZET6 练手板 + ESP-12F，官方 broker 113.249.110.7:1883）**：
  串口 `AT+CIPSTART="TCP","113.249.110.7",1883` → `-> ready` → `[MQTT] CONNACK ok` → `[MQTT] SUBACK ok`；
  用平台前端同款 web 凭证（从平台前端 app.js 取，运行前设环境变量
  `PLATFORM_MQTT_USER` / `PLATFORM_MQTT_PWD`，不写进仓库）向 `/152/ZNWLSXYJPT01/function/get` 下发
  `[{"id":"led","value":"50"}]`，板子回 `/152/ZNWLSXYJPT01/property/post`：`[{"id":"led","value":"50"}]`；
  串口同步 `[MQTT] downlink 27B` → `[ROLE] GATEWAY downlink led=50%` → `[ROLE] GATEWAY state [...]`。
  验证脚本 `tools/wifi_bridge/mqtt_probe.py`（纯标准库，web 凭证下发）。
- 串口 AT 透传版上板实测：启动横幅正常；`+++` 退出 ESP 透传态后手发 `AT` 回显 `AT\r\n\r\nOK\r\n`。
- **4G 路径（CLOUD_VIA_WIFI=0）仅编译/静态验证**（手上无 4G 模块 + SIM），上板前仍需实测。
- **2026-12-16 晚 槽位开关补进 config.h**：新增 `LINK_USE_BLE`、`LINK_USE_NB`，`radiolink.h` 的
  `RL_CFG_WIFI_BLE_SLOT` / `RL_CFG_4G_NB_SLOT` 默认按它们推导，并加 `LINK_USE_BLE && CLOUD_VIA_WIFI`
  的 `#error`。四组编译全 0 Error / 0 Warning：默认 4G 91144、WiFi 89488、`LINK_USE_BLE=1` 91144、
  `LINK_USE_NB=1` 91144（只改槽位常量，尺寸不变）；冲突组合 gcc -E 已验证报 #error。宿主 4 套测试全过。
- **2026-12-16 晚 没接的硬件不初始化（A+B）**：`BOARD_MIN_INIT` 删掉，`CompetitionConfig.h` 换成 7 个
  `BOARD_HAS_*` 逐项开关（默认全 1）；`main.c` 逐项 `#if` 包住初始化 + 对应 Task；`RC522_Init()` 返回值
  门控 `RC522_Task`；`ec600m.c`/`cell.h` 加 `CELL_ST_ABSENT`（AT 连续 3 轮无响应→停重试）。默认全 1 编译
  0/0：Code 91260 / RO 6780 / RW 476 / ZI 29940；`BOARD_HAS_*` 全 0：89708 / 6780 / 472 / 29944，0/0。
  宿主 4 套测试全过。**未上板**。
- 产物：`build/release/VET6_StdPeriph_GATEWAY_4G.hex`、`VET6_StdPeriph_GATEWAY_WIFI.hex`、
  `VET6_StdPeriph_AT_PASSTHROUGH.hex`；`Objects/VET6_StdPeriph.hex` 当前为 GATEWAY_WIFI。
- **2026-12-16 晚 适配层（cloud_payload）**：`role.c` 改调 `CloudPayload_*`；新增
  `Application/Middle/CloudPayload/{cloud_payload.c,.h}`、`CLOUD_PAYLOAD_MODE` 开关与
  `tools/host_test/tests/test_cloud_payload.c`（宿主测试 MODE0/MODE1 各 14/14）。
  GATEWAY+LoRa(4G) 91144/6676/472/29936、GATEWAY+WiFi 89488/6676/472/30992、
  GATEWAY+WiFi+扁平(MODE=1) 89456/6676/472/30992、AT 透传 8500/468/120/6264，全部 0/0；
  宿主 test_json 80/80、test_modbus 70/70、test_cloud_payload_mode0 14/14、mode1 14/14。
  `build/release/` 另存 `..._GATEWAY_WIFI_FLAT.hex`（MODE=1）。**适配层版未上板复验**
  （板子在队友那里）；按 `CLOUD_PAYLOAD_MODE=0` 与改前输出逐字节相同（宿主断言比对过），行为应与前版一致。
- WiFi/AP/格式说明：AP 已删除（`esp12.c` 只剩 STA）；`TEST_WIFI_BRIDGE` 测试桥**未进 main**
  （还在 `feat/wifi-test-bridge` 分支及本地 stash）。官方数组格式与 `Tools/Web/index.html`
  的扁平格式不同，两者不通用。
- **2026-12-16 深夜 新增配置网页工具**：`tools/config_editor/index.html`（45 宏 schema、表单、校验、diff、
  生成 `apply_config.bat`）+ `打开配置网页.bat` + `使用说明.md`；`.gitignore` 加 `apply_config*.bat`/`*.bak-*`。
  端到端测试（临时工程副本）：bat 写后只改 9 个目标行、其余字节一致（LF/结尾换行保持）、备份生成、
  回读 45/45 通过、重复运行无改动 exit 0、错误路径 exit 2、含单引号密码正确；Edge 无头渲染页面成功
  （42 字段 + 3 角色卡 + 占位符警告 + 生成按钮禁用）。**未在真实鼠标操作下点过 UI**（逻辑/生成均由 Node 测试覆盖）。
- **2026-12-17 早 配置网页改成 FSA 直写（方案1）**：`index.html` 新增「打开 User 文件夹（读+写）」+「保存到
  CompetitionConfig.h」（`showDirectoryPicker` → 备份 → 写 → 回读校验/失败还原；IndexedDB 记句柄 + 权限过期提示）；
  原「生成 bat」保留备用；修了 JS 正则不匹配 `\r` 的 CRLF bug（`applyToHeaderText` 先摘行尾 `\r` 再放回）。
  测试：Node `applyToHeaderText` 全过（改 9/回读 45/仅 9 行/原文件不变/CRLF 保留/无改动=0）；Edge 无头 + CDP +
  假 `User` 目录句柄跑通全流程 ALL PASS（已连接 45/45 → 改 3 项 → 已写入 3 项/回读 45/45 → 假文件只变 3 行、备份=原文、
  diff 归零）。**真实系统文件选择器需手动点一次**（自动化点不了）。
- **Windows 拦截下载 bat 的根因（2026-12-17）**：Edge 对 `file://` 页面下载的文件打 `ZoneId=4`（Restricted）→
  「无法打开这些文件 / Internet 安全设置阻止」。`Unblock-File` 或右键属性解除锁定可解；主流程已改为 FSA 直写（无下载）。
- **2026-12-17 上午 配置网页加本地小服务（自动相对路径 `../../User`）**：新增 `tools/config_editor/server.ps1`
  （PS 5.1 兼容、UTF-8 **带 BOM**；`TcpListener(Loopback, 0)` 随机空闲端口；`GET /`、`GET /api/read`、`POST /api/write`）；
  `打开配置网页.bat` 改为起动 server.ps1 并自动开浏览器（可透传参数）；`index.html` 加 `HTTP_MODE`（`http://127.0.0.1` 下自动
  `fetch('/api/read')` 读入、保存走 `POST /api/write`，隐藏「打开 User 文件夹」按钮）；file:// 的 FSA 直写与 bat 下载保留备用。
  自测（临时工程副本 + Windows PowerShell 5.1 + Edge 无头 CDP）：API 读/写/垃圾 400/同内容无备份 全过；页面自动连接 45/45 →
  改 3 项 → 已写入 3 项/回读 45/45 → 磁盘只变 3 行 + 1 个 `.bak-*`=原文、diff 归零 — **ALL PASS**；真实 bat→cmd→powershell→server
  实测 `/api/read` 200（7022B）。踩坑：server.ps1 无 BOM 时 PS 5.1 按 ANSI 读中文 → 语法错误；加 BOM 解决。
- **2026-12-17 上午 配置网页加波特率（board_config.h 5 个宏，共 50 个）**：`index.html` `SCHEMA` 加「十一、串口波特率」
（`BOARD_UART_DEBUG_BAUD` 115200 / `4G` 115200 / `RS485` 9600 / `LORA` 115200 / `WIFI` 115200；`file:'board'`，1200~4608000；2026-12-19 实测 LoRa 模块用 115200 正常）；
  `applyToHeaderText(text, values, file)` 按文件过滤；`connectServer/saveViaServer` 读写 `/api/read?f=board`；
  `server.ps1` 加 `$boardPath`、`?f=board` 路由与按文件校验（`__BOARD_CONFIG_H` / #define≥50）、各自 `.bak-`；
  FSA 备用改成选 `比赛工程` 根文件夹（`User`+`Config` 两个目录句柄）；`buildPs(jobs)` / `buildBat` 一次写两份文件；
  `fileInput` multiple；保存按钮在顶部（上一步已改）。
  测试：Node 逻辑 ALL PASS；HTTP E2E（PS5.1+Edge CDP 临时副本）ALL PASS（50/50 → 改 4 项 → 已写入 4 项/回读 50/50 →
  cfg 2 行变 + board 2 行变 + 各 1 个 bak；board 垃圾/冒充内容 400）；bat E2E ALL PASS；FSA E2E（CDP 假根目录）ALL PASS。
- **2026-12-17 上午 MQTT 长上行修复**：`mqtt_tcp.c` 原先只支持 1 字节剩余长度（必须 `<128`）。
  单节点官方属性数组 payload 118B + Topic 31B 时 remaining=151，`MqttTcp_Publish()` 返回 0 并打印
  `[MQTT] publish too long`，随后 `gw_publish()` 打印 `[ROLE] GATEWAY publish busy, retry next`。
  改为按 MQTT 3.1.1 编码 1~3 字节变长剩余长度（实际受 512B 帧缓冲限制）；`MqttTcp_SelfTest()` 加
  127/128/151 边界和长 PUBLISH 校验，新增宿主 `test_mqtt_tcp`。宿主全过（JSON 80/80、Modbus 70/70、
  cloud_payload 14/14 ×2、mqtt SelfTest=0）；Keil `GATEWAY+WiFi` 完整板 / 练手板变体均 0 Error / 0 Warning
  （89592 / 88040，均比旧版 +88B），更新 `build/release` 的 `GATEWAY_WIFI.hex`、`GATEWAY_BENCH_WIFI.hex`。
  **未上板复验**；接收拆帧仍按 1 字节剩余长度（当前下行帧都小于 128B）。
- **2026-12-17 上午 备用模式：NB-IoT 云出口 + 蓝牙主从演示**（`User/role.c`、`User/main.c`、
  `User/CompetitionConfig.h`、`tools/config_editor/index.html`、README）：
  - `LINK_USE_NB=1 && CLOUD_VIA_WIFI=0`：`role_cloud_ready()` 改看 `RadioLink_Ready(RL_MOD_NB)`，
    `role_cloud_send()` 改走 `RadioLink_Send(RL_MOD_NB, ...)`（即 `Nb_Publish`）；`Role_Init()` 跳过 `Cell_Init()`；
    下行沿用 `RL_MOD_NB → Role_OnLinkDownlink`。NB 默认 MQTT 参数对齐 4G 官方平台（不再是占位符）。
  - `LINK_USE_BLE=1`：`Role_Init/Role_Task` 只跑 `ble_ms_init()/ble_ms_task()`（官方实验 8-2 等价：
    GATEWAY=主机、NODE1/NODE2=从机；AT 配置→复位→主机 SCAN 10s→等 5s→CONNECT 固定从机 MAC；
    KEY1/KEY2 发 `+LED1 ON/OFF` 控制对端 LED1，收包带滑动匹配抗分片/粘包）。`LINK_USE_BLE=1` 时
    `main.c` 的 LED1 心跳跳过（LED1 交给对端命令）。**注意：只是 1 主 1 从演示，不接正式业务，不能同时带两个节点。**
  - 构建验证（Keil 5.24 / ARMCC 5.06u5，临时工程、`BOARD_HAS_*` 全 1 完整板，全部 0 Error / 0 Warning）：
    `GATEWAY_NB` 87360/6688/476/29940 → `VET6_StdPeriph_GATEWAY_NB.hex`（md5 E40FD28A…）；
    `GATEWAY_BLE_MASTER` 82068/6952/480/29784 → `…_GATEWAY_BLE_MASTER.hex`（753B6ACD…）；
    `NODE1_BLE_SLAVE` 81856/6976/476/28796 → `…_NODE1_BLE_SLAVE.hex`（A362275C…）；
    `NODE2_BLE_SLAVE` 81636/6904/476/28796 → `…_NODE2_BLE_SLAVE.hex`（9564C05D…）。
    另重编并更新 `GATEWAY_4G`（91364/6780/476/29940）与 `GATEWAY_WIFI`（89696/6688/476/30996）hex 作为回归。
    宿主 `build_and_run.ps1` 全过（test_json 80/80、test_modbus 70/70、cloud_payload 14/14 ×2、test_mqtt_tcp PASS）。
  - **NB 与 BLE 两条备用路径都未上板验证**：NB 驱动仍有待实物核对的 AT 命令（无 NB SIM/实物）；BLE 逻辑照官方
    8-2 移植但无实物（板子在队友处）。上板时先看 `link` 的 `uart4: nb ready`、`[BLE-MS]` 日志。

- **2026-12-17 下午 WiFi / 4G 可屏蔽（新增 `BOARD_HAS_WIFI` / `BOARD_HAS_4G`，默认 1）**：
  - `BOARD_HAS_WIFI=0`：屏蔽优先——不选 WiFi 槽/不初始化 Esp12/MqttTcp/不跑 Task，即使 `CLOUD_VIA_WIFI=1` 也不生效；
    实际云出口自动回落：`LINK_USE_NB=1`→NB，否则 `BOARD_HAS_4G=1`→4G，都没有→无云出口（`role_cloud_ready()` 返 false）。
    只有 `LINK_USE_BLE=1 && CLOUD_VIA_WIFI=1 && BOARD_HAS_WIFI=1` 才编译 `#error`。
  - `BOARD_HAS_4G=0`：不调 `Cell_Init` / 不跑 `Cell_Task`，`RL_CFG_4G_NB_SLOT` 变 NONE；`role_cloud_ready()` 在无 WiFi/NB 时返 false。
  - `RadioLink` 槽位规则、`role.c` 的云出口判断/初始化/日志同步；配置网页加两个字段并校验（现在是 53 宏：47 user + 6 board）。
  - Keil 5.24 变体全部 0 Error/0 Warning：`GATEWAY_4G_MASKWIFI` 91364/6780/476/29940（与 4G 同尺寸）、
    `GATEWAY_WIFI_MASK4G` 89696/6688/476/30996、`GATEWAY_NOCLOUD` 87260/6764/476/29940（新增
    `VET6_StdPeriph_GATEWAY_4G_MASKWIFI.hex` / `..._GATEWAY_WIFI_MASK4G.hex` / `..._GATEWAY_NOCLOUD.hex`）；
    回落语义验证：`CLOUD_VIA_WIFI=1 + BOARD_HAS_WIFI=0` 编出 91364（与 4G 一致）、再加 `LINK_USE_NB=1` 编出 87360（与 NB 一致）；
    回归重编 `GATEWAY_4G`、`GATEWAY_WIFI`、`GATEWAY_NB`、`GATEWAY_BLE_MASTER`、`NODE1/2_BLE_SLAVE` 尺寸/md5 与上午一致；
    当前本地配置（NODE1+WiFi）84416/6760/464/29592 仍 0/0。宿主 5 套全过；配置网页 Node 逻辑测得 FIELDS=53、53 宏识别无 missing、
    新校验/回落符合预期（E2E 未重跑）。

没有比赛板实物，因此本阶段不等同于上板验收；上板时要逐项确认模块供电、ESP/EC600M
固件版本、RS485 地址和 LoRa 网络参数。LCD 文字还要上板确认：不花屏、字号/颜色/背景/
透明叠加正确、中文 先密化中景园电子 与缺省问号框正常、局部刷新不触发看门狗复位。
命令台可在 USART1 115200 输入 `help` 查看全部命令。
