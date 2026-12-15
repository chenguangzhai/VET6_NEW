[CmdletBinding()]
param(
    [string]$Uv4 = 'D:\keil5\UV4\UV4.exe'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$project = Join-Path $root 'VET6_StdPeriph.uvprojx'
$logDir = Join-Path $root 'build_logs'
$releaseDir = Join-Path $root 'build\release'
New-Item -ItemType Directory -Force -Path $logDir, $releaseDir | Out-Null

if (-not (Test-Path -LiteralPath $Uv4)) {
    throw "Keil UV4 not found: $Uv4"
}

$xml = Get-Content -LiteralPath $project -Raw
$m = [regex]::Match($xml, '<Define>([^<]*)</Define>')
if (-not $m.Success) { throw 'Cannot find <Define> in uvprojx' }
$baseDefine = $m.Groups[1].Value

$variants = @(
    @{ Name = 'NODE1_LORA';    Defs = @() },
    @{ Name = 'NODE2_LORA';    Defs = @('APP_ROLE_NODE1=0','APP_ROLE_NODE2=1') },
    @{ Name = 'GATEWAY_LORA';  Defs = @('APP_ROLE_NODE1=0','APP_ROLE_GATEWAY=1') },
    @{ Name = 'NODE1_ZIGBEE';  Defs = @('LINK_USE_ZIGBEE=1') },
    @{ Name = 'NODE2_ZIGBEE';  Defs = @('APP_ROLE_NODE1=0','APP_ROLE_NODE2=1','LINK_USE_ZIGBEE=1') },
    @{ Name = 'GATEWAY_ZIGBEE';Defs = @('APP_ROLE_NODE1=0','APP_ROLE_GATEWAY=1','LINK_USE_ZIGBEE=1') }
)

function Invoke-Build {
    param([string]$ProjectFile, [string]$LogFile)
    & $Uv4 -b $ProjectFile -j0 -o $LogFile | Out-Null
    $text = Get-Content -LiteralPath $LogFile -Raw
    $summary = ($text -split "`r?`n" | Where-Object { $_ -match 'Error\(s\)|Program Size:' })
    return @{ ExitCode = $LASTEXITCODE; Text = $text; Summary = $summary }
}

$ok = $true
try {
    foreach ($v in $variants) {
        $defs = $baseDefine
        if ($v.Defs.Count -gt 0) { $defs = $defs + ',' + ($v.Defs -join ',') }
        $tmp = Join-Path $root ('_verify_' + $v.Name + '.uvprojx')
        [IO.File]::WriteAllText($tmp, ($xml -replace '<Define>[^<]*</Define>', ('<Define>' + $defs + '</Define>')), (New-Object Text.UTF8Encoding($false)))
        $log = Join-Path $logDir ($v.Name + '.log')
        $r = Invoke-Build -ProjectFile $tmp -LogFile $log
        Remove-Item -LiteralPath $tmp -Force
        $green = ($r.Text -match '0 Error\(s\), 0 Warning\(s\)')
        if (-not $green) { $ok = $false }
        $hex = Join-Path $root 'Objects\VET6_StdPeriph.hex'
        if ($green -and (Test-Path -LiteralPath $hex)) {
            Copy-Item -LiteralPath $hex -Destination (Join-Path $releaseDir ('VET6_StdPeriph_' + $v.Name + '.hex')) -Force
        }
        Write-Host ('{0,-16} {1}' -f $v.Name, ($r.Summary -join ' | '))
    }
}
finally {
    # 最后重编默认工程，确保 Objects 里留下的是默认 NODE1 + LoRa。
    $log = Join-Path $logDir 'default.log'
    $r = Invoke-Build -ProjectFile $project -LogFile $log
    Write-Host ('{0,-16} {1}' -f 'DEFAULT', ($r.Summary -join ' | '))
}

if (-not $ok) {
    Write-Error 'One or more role variants did not build with 0 Error / 0 Warning.'
    exit 1
}
Write-Host 'ALL 6 ROLE/LINK VARIANTS: 0 ERROR, 0 WARNING'
