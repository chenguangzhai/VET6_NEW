# 桌面回归：编译真实的 json_util.c / modbus_rtu.c / cloud_payload.c（不跑固件），执行纯协议断言。
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$proj = Split-Path -Parent (Split-Path -Parent $here)
$gcc = 'D:\mingw64\bin\gcc.exe'
if (-not (Test-Path -LiteralPath $gcc)) { throw "gcc not found: $gcc" }

# MinGW 的汇编器对含中文的输出路径支持不好，宿主产物放纯英文 TEMP 目录。
$work = Join-Path $env:TEMP 'vet6_spl_host_test'
$obj = Join-Path $work 'obj'
$bin = Join-Path $work 'bin'
New-Item -ItemType Directory -Force -Path $obj, $bin | Out-Null
$stubs = Join-Path $here 'stubs'
$jsonDir = Join-Path $proj 'Application\Middle\Json'
$cloudDir = Join-Path $proj 'Application\Middle\CloudPayload'
$userDir = Join-Path $proj 'User'
$modbusDir = Join-Path $proj 'Application\Middle\Modbus'
$uartDir = Join-Path $proj 'Application\BSP\UART'
$mqttDir = Join-Path $proj 'Application\Middle\MqttTcp'
$radioLinkDir = Join-Path $proj 'Application\BSP\RadioLink'
$downlinkDir = Join-Path $proj 'Application\Middle\Downlink'
$nodeReportDir = Join-Path $proj 'Application\Middle\NodeReport'
$buzzerDir = Join-Path $proj 'Application\BSP\Buzzer'
$cjsonDir = Join-Path $proj 'ThirdParty\cJSON'
$inc = @("-I$stubs", "-I$jsonDir", "-I$cloudDir", "-I$userDir", "-I$modbusDir", "-I$uartDir", "-I$mqttDir", "-I$radioLinkDir", "-I$downlinkDir", "-I$nodeReportDir", "-I$buzzerDir", "-I$cjsonDir")
$cflags = @('-std=c11','-O1','-g','-Wall')

function Compile-One([string]$src, [string]$name, [string[]]$extra = @()) {
    $o = Join-Path $obj $name
    & $gcc @cflags @inc @extra '-c' $src '-o' $o
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $src" }
    return $o
}

$stub = Compile-One (Join-Path $here 'stubs\host_stubs.c') 'host_stubs.o'
$json = Compile-One (Join-Path $proj 'Application\Middle\Json\json_util.c') 'json_util.o'
$modbus = Compile-One (Join-Path $proj 'Application\Middle\Modbus\modbus_rtu.c') 'modbus_rtu.o'
$cjson = Compile-One (Join-Path $proj 'ThirdParty\cJSON\cJSON.c') 'cJSON.o'
$cloud = Compile-One (Join-Path $proj 'Application\Middle\CloudPayload\cloud_payload.c') 'cloud_payload.o'
$cloud1 = Compile-One (Join-Path $proj 'Application\Middle\CloudPayload\cloud_payload.c') 'cloud_payload_m1.o' @('-DCLOUD_PAYLOAD_MODE=1')
$uplink = Compile-One (Join-Path $proj 'Application\Middle\CloudPayload\uplink_custom.c') 'uplink_custom.o'
$uplinkGen = Compile-One (Join-Path $proj 'User\uplink_gen.c') 'uplink_gen.o'
$cloud2 = Compile-One (Join-Path $proj 'Application\Middle\CloudPayload\cloud_payload.c') 'cloud_payload_m2.o' @('-DCLOUD_PAYLOAD_MODE=2')
$mqtt = Compile-One (Join-Path $proj 'Application\Middle\MqttTcp\mqtt_tcp.c') 'mqtt_tcp.o'
$dlcustom = Compile-One (Join-Path $proj 'Application\Middle\Downlink\dl_custom.c') 'dl_custom.o'
$dlgen = Compile-One (Join-Path $proj 'User\dl_gen.c') 'dl_gen.o'
$dlactions = Compile-One (Join-Path $proj 'User\dl_actions.c') 'dl_actions.o'
$nodereport = Compile-One (Join-Path $proj 'Application\Middle\NodeReport\node_report.c') 'node_report.o' @('-DBOARD_HAS_BUZZER=1')
$nrptgen = Compile-One (Join-Path $proj 'User\node_report_gen.c') 'node_report_gen.o'

$allPass = $true
foreach ($suite in @(
    @{ Name='test_json';   Src='tests\test_json.c';   Objs=@($json,$cjson,$stub);              Defines=@() },
    @{ Name='test_modbus'; Src='tests\test_modbus.c'; Objs=@($modbus,$stub);                    Defines=@() },
    @{ Name='test_cloud_payload_mode0'; Src='tests\test_cloud_payload.c'; Objs=@($cloud,$json,$cjson,$stub);  Defines=@() },
    @{ Name='test_cloud_payload_mode1'; Src='tests\test_cloud_payload.c'; Objs=@($cloud1,$json,$cjson,$stub); Defines=@('-DCLOUD_PAYLOAD_MODE=1') },
    @{ Name='test_cloud_payload_mode2'; Src='tests\test_cloud_payload.c'; Objs=@($cloud2,$uplink,$uplinkGen,$json,$cjson,$stub); Defines=@('-DCLOUD_PAYLOAD_MODE=2') },
    @{ Name='test_mqtt_tcp'; Src='tests\test_mqtt_tcp.c'; Objs=@($mqtt,$stub); Defines=@() },
    @{ Name='test_json_cmd'; Src='tests\test_json_cmd.c'; Objs=@($json,$cjson,$cloud,$stub); Defines=@() },
    @{ Name='test_dl_custom'; Src='tests\test_dl_custom.c'; Objs=@($dlcustom,$dlgen,$dlactions,$json,$cjson,$stub); Defines=@() },
    @{ Name='test_node_report'; Src='tests\test_node_report.c'; Objs=@($nodereport,$json,$cjson,$stub); Defines=@() }
)) {
    $o = Compile-One (Join-Path $here $suite.Src) ($suite.Name + '.o') $suite.Defines
    $exe = Join-Path $bin ($suite.Name + '.exe')
    & $gcc @($o) @($suite.Objs) '-o' $exe '-lm'
    if ($LASTEXITCODE -ne 0) { throw "link failed: $($suite.Name)" }
    $lines = & $exe
    $lines | ForEach-Object { Write-Host $_ }
    $last = $lines | Where-Object { $_ -match '^RESULT\s+\S+\s+(PASS|FAIL)\s' } | Select-Object -Last 1
    if (-not $last -or $last -notmatch '\sPASS\s') { $allPass = $false }
}
if (-not $allPass) { Write-Error 'host test failed'; exit 1 }
Write-Host 'HOST TESTS PASS'
