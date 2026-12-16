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
ThirdParty/     cJSON
```

`Application/BSP/LCD/` 下还有 `LCD_Data.c/.h`（从参考工程移植并修复的 LCD_Printf 字库，见第 7 节）。

`Config/board_config.h` 是引脚唯一入口（所有模块默认全部初始化，和原 HAL 工程默认配置一致；
不需要某个外设时，直接注释掉 `User/main.c` 里对应的初始化/任务调用即可）。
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
| 链路 | `LINK_USE_ZIGBEE` | 0=LoRa，1=ZigBee |
| 4G MQTT | `CELL_MQTT_HOST/PORT/CLIENT_ID/USER/PASS/PUB_TOPIC/SUB_TOPIC` | 服务器、账号/设备名、上下行 Topic |
| LoRa | `LORA_NETWORK_ID` | 24 位网络 ID，节点与网关一致 |
| WiFi | `ESP12_MODE_AP`、`ESP12_STA_SSID/PWD`、`ESP12_TCP_SERVER_IP/PORT`、`ESP12_AP_SSID/PWD/CHANNEL/ENC`、`ESP12_TCP_PORT` | STA/AP 模式、热点名/密码、TCP 地址 |
| ZigBee | `ZIGBEE_DEF_DEVTYPE`、`ZIGBEE_DEF_PANID` | 默认设备角色、PANID |
| NB-IoT | `NB_APN`、`NB_MQTT_HOST/PORT/CLIENT_ID/USER/PASS/PUB_TOPIC/SUB_TOPIC` | APN 与平台 MQTT 参数 |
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
| 按键 | KEY1=PC3、KEY2=PC13，下拉，按下为 1 |
| RC522 | PE2=CS、PE3=SCK、PE4=MOSI、PE5=MISO、PE6=RST |
| W25Q16 | PB12=CS、PB13=CLK、PB14=MOSI、PB15=MISO |
| I2C2（RX8010 等） | PB10=SCL、PB11=SDA |
| LCD / 触摸 | PC6~PC8 + PD10~PD15 |
| CAN1 | PD0=RX、PD1=TX，500 kbps |
| 看门狗 | PA8 / TPL5010 DONE |

## 7. LCD 文字显示：LCD_Printf

`Application/BSP/LCD/` 下除原 `lcd_ili9341.c/.h`（初始化、填充、画点保留不变）外，新增了：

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

> 本分支是 `feat/wifi-test-bridge`（测试分支）：默认 `TEST_WIFI_BRIDGE=1`、默认角色 `GATEWAY`，所以直接 Rebuild
> 得到的是 **GATEWAY 测试桥固件**（Code/RO/RW/ZI = 90896 / 6760 / 472 / 30464）。下面带 `TEST_WIFI_BRIDGE=0`
> 的正式构建（91760 等）来自 `main`，正式发布/比赛请切回 `main`（`main` 不含测试桥）。

- 正式默认 `GATEWAY + LoRa`（`TEST_WIFI_BRIDGE=0`）：**0 Error / 0 Warning**，Code/RO/RW/ZI = 91760 / 6676 / 472 / 30464 字节；
- `NODE1 / NODE2 / GATEWAY` × `LoRa / ZigBee` 六种组合（临时工程显式传全三个角色宏），
  全部 **0 Error / 0 Warning**；不引用文字接口时：NODE1 86360/6748/464/30112、NODE2 85716/6752/464/29432、
  GATEWAY 91760/6676/472/30464（LoRa 与 ZigBee 同尺寸）。
  2026-12-15 晚依次修了：NODE2 的 ZigBee 接收回调（`node2_zigbee_rx`，NODE2 +184 B）；RadioLink 开机补切/默认 WiFi
  初始化（六组各 +36 B）；2026-12-16 的 WiFi 上下行测试桥（在 `feat/wifi-test-bridge` 分支，仅测试用；正式构建 0 时只让 GATEWAY 多 20 B，NODE1/NODE2 不变）。
  此外 `TEST_WIFI_BRIDGE=1` 的三个测试构建也全部 0 Error / 0 Warning：NODE1 85460/6832/464/30112、
  NODE2 84824/6836/464/29432、GATEWAY 90896/6760/472/30464（跳过 LCD 等外设初始化，只用于 ZET6 测试桥）；
- 临时把全部文字接口和字库都引用上（最坏情况，该次实测在补 ZigBee 回调/RadioLink 修复之前）六组仍全部 **0 Error / 0 Warning**；
  当时最大角色 GATEWAY：Code/RO/RW/ZI = 93772 / 25616 / 472 / 30464 字节
  （ROM 119860 B ≈ 117.1 KB，RAM 30936 B ≈ 30.2 KB，512 KB / 64 KB 内）；后续修复/测试桥只增加了 36~256 B 代码；
- 文字接口另用临时宿主仿真（GPIO 桩解码软件 SPI，还原 240×320 帧缓冲）逐像素验证：
  ASCII 四档字号、中文查表/缺省图、裁剪、叠加模式、整数/两位小数、`LCD_Printf` 多参数与
  255 字节截断，58/58 通过（该仿真脚本未放进本仓库）；
- 协议纯逻辑宿主测试：JSON **80/80**、Modbus **70/70**；
- 六种固件在 `build/release/VET6_StdPeriph_<ROLE>_<LINK>.hex`，最终产物见
  `Objects/VET6_StdPeriph.hex`（默认 GATEWAY + LoRa）。

在 Keil 里按第 5 节切换 Define 后 Rebuild 即可得到其它角色/链路。
只跑 JSON/Modbus 宿主回归（需要 `D:\mingw64\bin\gcc.exe`）：

```powershell
pwsh -File tools\host_test\build_and_run.ps1
```

没有比赛板实物，因此本阶段不等同于上板验收；上板时要逐项确认模块供电、ESP/EC600M
固件版本、RS485 地址和 LoRa 网络参数。LCD 文字还要上板确认：不花屏、字号/颜色/背景/
透明叠加正确、中文 先密化中景园电子 与缺省问号框正常、局部刷新不触发看门狗复位。
命令台可在 USART1 115200 输入 `help` 查看全部命令。

## 9. ZET6 + WiFi 上下行测试桥（没有 VET6 实物时）

`TEST_WIFI_BRIDGE`（`User/CompetitionConfig.h`）是测试专用开关：用一块 ZET6 板 + 一个
ESP-12F + PC，把 `比赛工程` 的上行/下行逻辑经 WiFi 走一遍。**`main` 分支没有测试桥；本分支
`feat/wifi-test-bridge` 默认 `1`（测试态）**，直接编译就是测试桥固件（默认 GATEWAY）。

- 本分支已默认开启（`TEST_WIFI_BRIDGE=1`）；只要角色仍用 `APP_ROLE_NODE1/NODE2/GATEWAY` 三选一
  （默认 GATEWAY，换测 NODE1/NODE2 时改角色宏，或直接烧 `build/release/VET6_StdPeriph_TEST_WIFI_*.hex`）；
  `TEST_WIFI_BRIDGE=1` 下 `radiolink.h` 的槽位自动变成
  WiFi / NONE / NONE（不要求 LoRa/ZigBee/4G），`main.c` 只初始化 PWM + ADC + 无线槽 + 角色 + CLI
  （跳过 W25Q16/I2C/RTC/LCD/触摸/CAN/蜂鸣器/RC522，避免在 ZET6 错脚上误动作）。
  若临时要在本分支编正式固件：把 `TEST_WIFI_BRIDGE` 改 0 或 Keil Define 传 `TEST_WIFI_BRIDGE=0`。
- WiFi 默认按 AP 测试配置：热点 `VET6_WIFI_TEST`，密码 `12345678`，TCP 端口 `8080`；PC 先连这个热点，
  再跑 PC 脚本（默认连 `192.168.4.1:8080`；不同模块固件/改了 AP 配置则用 `--host/--port` 改）。
  PC 脚本只用 Python 标准库，不参与固件编译：

  ```powershell
  python tools\wifi_bridge\wifi_test.py --role gateway
  python tools\wifi_bridge\wifi_test.py --role node1
  python tools\wifi_bridge\wifi_test.py --role node2
  ```

- 测的路径：
  - **node1**：板每 5 s 发 `{"Temp","Hum","ILL","SMOKE"}`，脚本收到一帧即 PASS（无温湿度传感器时 Temp/Hum 为 `--`）；
  - **node2**：先收 `{"motor":"..."}` 状态；脚本发 `{"cmd":"motor","value":"2"}`，`ServoMotor_Stop()` 置 FAULT=2，
    随后应收到 `{"motor":"2"}`（串口同时打印 `[ROLE] NODE2 rx motor value=2`）；
  - **gateway**：脚本模拟 NODE1/NODE2 发节点 JSON → 网关回 `[{"id":"Temp","value":"25.2"},...]` 属性数组；
    发平台下行 `[{"id":"led","value":"50"}]` → 状态回 `[{"id":"led","value":"50"}]`；发
    `[{"id":"motor","value":"0"}]` → 收到网关转发的 `{"cmd":"motor","value":"0"}`。
- 上板前先确认 ZET6 板接线：调试 USART1（PA9/PA10，115200）、ESP-12F 的 USART2（PA2/PA3，115200）、
  `PB0=0` 选 WiFi、`PE7` 复位；ESP-12F 要是 AT 固件。串口先看到 `[WIFI] init mode=AP`；PC 连上热点后
  `link` 的 `usart2` 应为 `wifi state=ready ready=yes`。没看到的话先查接线/供电/AT 固件，不要先怀疑业务。
- 限制：测试桥只验证角色协议/状态机 + WiFi 驱动，不等于 LoRa/ZigBee/4G 射频和比赛平台已验收；
  测试完切回 `main` 分支即正式版（或把 `TEST_WIFI_BRIDGE` 改 0 重编正式六组）。详细设计、待确认项和风险见
  `学习笔记/00-收件箱/备赛/WiFi上下行测试桥方案-2026-12-15.md`。
