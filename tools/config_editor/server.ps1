# ============================================================================
#  VET6 配置网页 · 本地小服务（只监听 127.0.0.1）
#  由 启动配置网页.bat 启动；按脚本位置相对定位 ../../User/CompetitionConfig.h
#    - GET  /            → tools/config_editor/index.html
#    - GET  /api/read    → User/CompetitionConfig.h 原文（text/plain）
#    - POST /api/write   → 写入新的头文件全文（UTF-8）；写前备份、写后回读校验
#  不联网；关掉窗口 = 停服务；端口用系统分配的空闲端口（或 -Port 指定）。
# ============================================================================
param(
    [int]$Port = 0,
    [switch]$NoBrowser
)

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }

$scriptDir = $PSScriptRoot
if (-not $scriptDir) { $scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path }

$projRoot   = [System.IO.Path]::GetFullPath((Join-Path $scriptDir '..\..'))
$headerPath = Join-Path $projRoot 'User\CompetitionConfig.h'
$boardPath  = Join-Path $projRoot 'Config\board_config.h'
$pagePath   = Join-Path $scriptDir 'index.html'
$enc        = New-Object System.Text.UTF8Encoding($false)
$iso        = [System.Text.Encoding]::GetEncoding(28591)

function Send-Response {
    param($Stream, [int]$Code, [string]$Text, [string]$ContentType, [byte[]]$Body, $ExtraHeaders)
    if ($null -eq $Body) { $Body = [byte[]]@() }
    $sb = New-Object System.Text.StringBuilder
    [void]$sb.Append('HTTP/1.1 ' + $Code + ' ' + $Text + "`r`n")
    [void]$sb.Append('Content-Type: ' + $ContentType + "`r`n")
    [void]$sb.Append('Content-Length: ' + $Body.Length + "`r`n")
    [void]$sb.Append("Cache-Control: no-store`r`n")
    [void]$sb.Append("Connection: close`r`n")
    if ($null -ne $ExtraHeaders) {
        foreach ($k in $ExtraHeaders.Keys) {
            [void]$sb.Append($k + ': ' + $ExtraHeaders[$k] + "`r`n")
        }
    }
    [void]$sb.Append("`r`n")
    $hb = [System.Text.Encoding]::ASCII.GetBytes($sb.ToString())
    $Stream.Write($hb, 0, $hb.Length)
    if ($Body.Length -gt 0) { $Stream.Write($Body, 0, $Body.Length) }
    $Stream.Flush()
}

if (-not (Test-Path -LiteralPath $headerPath)) {
    Write-Host ('[ERROR] 找不到头文件: ' + $headerPath)
    exit 1
}
if (-not (Test-Path -LiteralPath $boardPath)) {
    Write-Host ('[ERROR] 找不到板级配置: ' + $boardPath)
    exit 1
}
if (-not (Test-Path -LiteralPath $pagePath)) {
    Write-Host ('[ERROR] 找不到页面: ' + $pagePath)
    exit 1
}

$ep = New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Loopback, $Port)
$listener = New-Object System.Net.Sockets.TcpListener($ep)
$listener.Start()
$realPort = $listener.LocalEndpoint.Port
$rootUrl = 'http://127.0.0.1:' + $realPort + '/'

Write-Host ''
Write-Host '========== VET6 配置网页 · 本地服务 =========='
Write-Host ('工程目录 : ' + $projRoot)
Write-Host ('头文件   : ' + $headerPath)
Write-Host ('板级配置 : ' + $boardPath)
Write-Host ('网址     : ' + $rootUrl)
Write-Host '网页应已自动打开；改完配置点「保存」即可写回（自动备份 + 回读校验）。'
Write-Host '关闭这个窗口 = 停止服务。'
Write-Host ''

if (-not $NoBrowser) {
    try { Start-Process $rootUrl } catch { Write-Host ('自动打开浏览器失败，请手动打开: ' + $rootUrl) }
}

try {
    while ($true) {
        $client = $listener.AcceptTcpClient()
        try {
            $client.ReceiveTimeout = 5000
            $client.SendTimeout = 5000
            $stream = $client.GetStream()
            $buf = New-Object byte[] 8192
            $ms = New-Object System.IO.MemoryStream
            $all = [byte[]]@()
            $headEnd = -1
            $sep = "`r`n`r`n"

            while ($true) {
                $n = $stream.Read($buf, 0, $buf.Length)
                if ($n -le 0) { break }
                $ms.Write($buf, 0, $n)
                $all = $ms.ToArray()
                $s = $iso.GetString($all)
                $headEnd = $s.IndexOf($sep)
                if ($headEnd -ge 0) { break }
                if ($all.Length -gt 1048576) { break }
            }
            if ($headEnd -lt 0) { $client.Close(); continue }

            $headStr = $iso.GetString($all, 0, $headEnd)
            $bodyStart = $headEnd + 4
            $headLines = $headStr -split "`r`n"
            $reqLine = $headLines[0]
            $rp = $reqLine -split ' '
            if ($rp.Length -lt 2) { $client.Close(); continue }
            $method = $rp[0].ToUpper()
            $urlPath = ($rp[1] -split '\?')[0]
            $fileKey = 'user'
            if ($rp[1] -match '[?&]f=board') { $fileKey = 'board' }
            $targetPath = $headerPath
            if ($fileKey -eq 'board') { $targetPath = $boardPath }

            $hdr = @{}
            for ($i = 1; $i -lt $headLines.Length; $i++) {
                $line = $headLines[$i]
                $c = $line.IndexOf(':')
                if ($c -gt 0) {
                    $hdr[$line.Substring(0, $c).Trim().ToLower()] = $line.Substring($c + 1).Trim()
                }
            }
            $clen = 0
            if ($hdr.ContainsKey('content-length')) {
                try { $clen = [int]$hdr['content-length'] } catch { $clen = 0 }
            }
            while (($all.Length - $bodyStart) -lt $clen) {
                $n = $stream.Read($buf, 0, $buf.Length)
                if ($n -le 0) { break }
                $ms.Write($buf, 0, $n)
                $all = $ms.ToArray()
            }
            $blen = $all.Length - $bodyStart
            if ($blen -lt 0) { $blen = 0 }
            if ($clen -gt 0 -and $blen -gt $clen) { $blen = $clen }
            $bodyBytes = New-Object byte[] $blen
            if ($blen -gt 0) { [Array]::Copy($all, $bodyStart, $bodyBytes, 0, $blen) }

            if ($method -eq 'GET' -and ($urlPath -eq '/' -or $urlPath -eq '/index.html')) {
                $fb = [System.IO.File]::ReadAllBytes($pagePath)
                Send-Response $stream 200 'OK' 'text/html; charset=utf-8' $fb $null
            }
            elseif ($method -eq 'GET' -and $urlPath -eq '/api/read') {
                $tb = [System.IO.File]::ReadAllBytes($targetPath)
                $ex = @{ 'X-Config-Path' = [System.Uri]::EscapeDataString($targetPath) }
                Send-Response $stream 200 'OK' 'text/plain; charset=utf-8' $tb $ex
            }
            elseif ($method -eq 'POST' -and $urlPath -eq '/api/write') {
                $newText = $enc.GetString($bodyBytes)
                $why = ''
                if ($newText.Length -lt 1000 -or $newText.Length -gt 60000) {
                    $why = '长度异常'
                }
                elseif ($fileKey -eq 'board') {
                    if ($newText -notmatch '(?m)^\s*#ifndef\s+__BOARD_CONFIG_H') {
                        $why = '不是 board_config.h（缺 #ifndef __BOARD_CONFIG_H）'
                    }
                    elseif (([regex]::Matches($newText, '(?m)^\s*#define\s+')).Count -lt 50) {
                        $why = '#define 数量不足（<50）'
                    }
                }
                else {
                    if ($newText -notmatch '(?m)^\s*#ifndef\s+__COMPETITION_CONFIG_H') {
                        $why = '不是 CompetitionConfig.h（缺 #ifndef __COMPETITION_CONFIG_H）'
                    }
                    elseif (([regex]::Matches($newText, '(?m)^\s*#define\s+')).Count -lt 40) {
                        $why = '#define 数量不足（<40）'
                    }
                }
                if ($why -ne '') {
                    $rj = @{ ok = $false; error = $why } | ConvertTo-Json -Compress
                    Send-Response $stream 400 'Bad Request' 'application/json; charset=utf-8' $enc.GetBytes($rj) $null
                }
                else {
                    $orig = [System.IO.File]::ReadAllText($targetPath, $enc)
                    if ($orig -eq $newText) {
                        $rj = @{ ok = $true; backup = '' } | ConvertTo-Json -Compress
                        Send-Response $stream 200 'OK' 'application/json; charset=utf-8' $enc.GetBytes($rj) $null
                    }
                    else {
                        $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
                        $bak = $targetPath + '.bak-' + $stamp
                        $k = 1
                        while (Test-Path -LiteralPath $bak) {
                            $bak = $targetPath + '.bak-' + $stamp + '-' + $k
                            $k++
                        }
                        Copy-Item -LiteralPath $targetPath -Destination $bak -Force
                        try {
                            [System.IO.File]::WriteAllText($targetPath, $newText, $enc)
                            $after = [System.IO.File]::ReadAllText($targetPath, $enc)
                            if ($after -ne $newText) { throw '回读不一致' }
                            $rj = @{ ok = $true; backup = $bak } | ConvertTo-Json -Compress
                            Send-Response $stream 200 'OK' 'application/json; charset=utf-8' $enc.GetBytes($rj) $null
                            Write-Host ('[' + (Get-Date -Format 'HH:mm:ss') + '] 已写入 ' + $targetPath + '   备份: ' + (Split-Path -Leaf $bak))
                        }
                        catch {
                            Copy-Item -LiteralPath $bak -Destination $targetPath -Force
                            $rj = @{ ok = $false; error = ('写入失败，已还原: ' + $_.Exception.Message) } | ConvertTo-Json -Compress
                            Send-Response $stream 500 'Internal Server Error' 'application/json; charset=utf-8' $enc.GetBytes($rj) $null
                        }
                    }
                }
            }
            elseif ($urlPath -eq '/favicon.ico') {
                Send-Response $stream 204 'No Content' 'image/x-icon' ([byte[]]@()) $null
            }
            else {
                Send-Response $stream 404 'Not Found' 'text/plain; charset=utf-8' $enc.GetBytes('404') $null
            }
        }
        catch {
            # 单个请求出错不影响服务继续跑
        }
        finally {
            try { $client.Close() } catch { }
        }
    }
}
finally {
    try { $listener.Stop() } catch { }
}
