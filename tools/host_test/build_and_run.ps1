# 桌面回归：编译真实的 json_util.c / modbus_rtu.c（不跑固件），执行纯协议断言。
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
$modbusDir = Join-Path $proj 'Application\Middle\Modbus'
$uartDir = Join-Path $proj 'Application\BSP\UART'
$cjsonDir = Join-Path $proj 'ThirdParty\cJSON'
$inc = @("-I$stubs", "-I$jsonDir", "-I$modbusDir", "-I$uartDir", "-I$cjsonDir")
$cflags = @('-std=c11','-O1','-g','-Wall')

function Compile-One([string]$src, [string]$name) {
    $o = Join-Path $obj $name
    & $gcc @cflags @inc '-c' $src '-o' $o
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $src" }
    return $o
}

$stub = Compile-One (Join-Path $here 'stubs\host_stubs.c') 'host_stubs.o'
$json = Compile-One (Join-Path $proj 'Application\Middle\Json\json_util.c') 'json_util.o'
$modbus = Compile-One (Join-Path $proj 'Application\Middle\Modbus\modbus_rtu.c') 'modbus_rtu.o'
$cjson = Compile-One (Join-Path $proj 'ThirdParty\cJSON\cJSON.c') 'cJSON.o'

$allPass = $true
foreach ($suite in @(
    @{ Name='test_json';   Src='tests\test_json.c';   Objs=@($json,$cjson,$stub) },
    @{ Name='test_modbus'; Src='tests\test_modbus.c'; Objs=@($modbus,$stub) }
)) {
    $o = Compile-One (Join-Path $here $suite.Src) ($suite.Name + '.o')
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
