# Запись лога P1 по Wi-Fi: ноутбук подключается к точке доступа P1 (cfg::kOtaSsid) и пишет
# TCP-поток (cfg::kWifiLogPort) в logs\ — тот же формат, что у log.ps1 с USB
# (candump -L + строки «# ...»), читается tools\analyze.ps1 и tools\replay.ps1.
#
#   .\tools\wifi_log.ps1                  # до Ctrl+C, logs\2026-12-06_12-00-00_wifi.log
#   .\tools\wifi_log.ps1 -Tag poezdka     # logs\..._poezdka.log
#   .\tools\wifi_log.ps1 -NoConnect       # Wi-Fi ноутбука уже в сети P1
#
# Обрывы (P1 выключили, уехали из зоны) не страшны: скрипт ждёт и переподключается,
# каждая сессия — в тот же файл со строкой «# wifi_log reconnect ...».
# Внимание: пока ноутбук в сети P1, интернета через Wi-Fi у него нет.
param(
    [string]$Tag = 'wifi',
    [switch]$NoConnect,
    [string]$Ip = '192.168.4.1',
    [int]$Port = 0,
    [int]$Seconds = 0          # 0 — писать до Ctrl+C
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
$Cfg = Join-Path $Root 'src\board_config.h'

function Get-Cfg([string]$name, [string]$pattern) {
    $m = Select-String -Path $Cfg -Pattern "$name\s*=\s*$pattern" -Encoding UTF8 | Select-Object -First 1
    if (-not $m) { throw "Не найден $name в $Cfg" }
    return $m.Matches[0].Groups[1].Value
}
$Ssid = Get-Cfg 'kOtaSsid' '"([^"]+)"'
$Password = Get-Cfg 'kOtaPassword' '"([^"]+)"'
if ($Port -le 0) { $Port = [int](Get-Cfg 'kWifiLogPort' '(\d+)') }

function Get-CurrentSsid {
    $line = netsh wlan show interfaces | Where-Object { $_ -match '^\s*SSID\s*:\s*(.+)$' } | Select-Object -First 1
    if ($line -and $line -match '^\s*SSID\s*:\s*(.+)$') { return $Matches[1].Trim() }
    return $null
}

function Set-WifiProfile {
    $xml = @"
<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
  <name>$Ssid</name>
  <SSIDConfig><SSID><name>$Ssid</name></SSID></SSIDConfig>
  <connectionType>ESS</connectionType>
  <connectionMode>manual</connectionMode>
  <MSM><security>
    <authEncryption><authentication>WPA2PSK</authentication><encryption>AES</encryption><useOneX>false</useOneX></authEncryption>
    <sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>$Password</keyMaterial></sharedKey>
  </security></MSM>
</WLANProfile>
"@
    $tmp = Join-Path $env:TEMP "p1-log-$Ssid.xml"
    Set-Content -Path $tmp -Value $xml -Encoding UTF8
    try { netsh wlan add profile filename="$tmp" user=current | Out-Null }
    finally { Remove-Item $tmp -ErrorAction SilentlyContinue }
}

function Ensure-Wifi {
    if ($NoConnect) { return }
    if ((Get-CurrentSsid) -eq $Ssid) { return }
    netsh wlan connect name="$Ssid" | Out-Null
    Start-Sleep -Seconds 3
}

$LogDir = Join-Path $Root 'logs'
New-Item -ItemType Directory -Force $LogDir | Out-Null
$safeTag = $Tag -replace '[^\w\-]', '_'
$LogPath = Join-Path $LogDir ((Get-Date -Format 'yyyy-MM-dd_HH-mm-ss') + "_$safeTag.log")
$writer = New-Object System.IO.StreamWriter($LogPath, $false, (New-Object System.Text.UTF8Encoding $false))

if (-not $NoConnect) { Set-WifiProfile }
$prevSsid = Get-CurrentSsid
Write-Host "Лог: $LogPath  (Wi-Fi $Ssid, tcp://${Ip}:$Port, остановка — Ctrl+C)"

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$total = 0; $frames = 0; $bytes = 0; $sessions = 0
$lastStatus = 0
$buf = New-Object byte[] 65536
$pending = ''
$enc = [System.Text.Encoding]::UTF8

function Done { $Seconds -gt 0 -and $sw.Elapsed.TotalSeconds -ge $Seconds }

try {
    while (-not (Done)) {
        Ensure-Wifi
        $tcp = New-Object System.Net.Sockets.TcpClient
        try {
            $ar = $tcp.BeginConnect($Ip, $Port, $null, $null)
            if (-not $ar.AsyncWaitHandle.WaitOne(3000) -or -not $tcp.Connected) { throw 'нет соединения' }
            $tcp.EndConnect($ar)
        } catch {
            $tcp.Close()
            Write-Host ("{0:HH:mm:ss} жду P1 (Wi-Fi: {1}) ..." -f (Get-Date), (Get-CurrentSsid))
            Start-Sleep -Seconds 2
            continue
        }
        $sessions++
        $tcp.ReceiveTimeout = 5000
        $stream = $tcp.GetStream()
        # Часы P1: местное время в секундах от 1970 (у P1 нет своего источника времени)
        $local = [long]((Get-Date) - (Get-Date -Date "1970-01-01")).TotalSeconds
        $cmd = $enc.GetBytes("time $local`n")
        $stream.Write($cmd, 0, $cmd.Length)
        $note = "# wifi_log connect {0} session {1} pc_time {2:o}`n" -f $Ip, $sessions, (Get-Date)
        $writer.Write($note)
        Write-Host $note.TrimEnd() -ForegroundColor Green
        $pending = ''
        try {
            while (-not (Done)) {
                $n = $stream.Read($buf, 0, $buf.Length)   # 5 с тишины — исключение, переподключаемся
                if ($n -le 0) { throw 'соединение закрыто' }
                $bytes += $n
                $chunk = $enc.GetString($buf, 0, $n)
                $writer.Write($chunk)
                $parts = ($pending + $chunk) -split "`n"
                $pending = $parts[-1]
                for ($i = 0; $i -lt $parts.Length - 1; $i++) {
                    $line = $parts[$i]
                    $total++
                    if ($line.StartsWith('#')) {
                        if ($line -notlike '# P1 state*') { Write-Host $line }
                    } else { $frames++ }
                }
                if ($sw.ElapsedMilliseconds - $lastStatus -ge 5000) {
                    $writer.Flush()
                    $lastStatus = $sw.ElapsedMilliseconds
                    Write-Host ("{0:HH:mm:ss} кадров {1}  {2:N1} МБ" -f (Get-Date), $frames, ($bytes / 1MB)) -ForegroundColor DarkGray
                }
            }
        } catch {
            Write-Host ("{0:HH:mm:ss} обрыв: {1}" -f (Get-Date), $_.Exception.Message) -ForegroundColor Yellow
        } finally {
            $writer.Write("`n# wifi_log disconnect pc_time {0:o}`n" -f (Get-Date))
            $writer.Flush()
            $tcp.Close()
        }
    }
} finally {
    $writer.Flush()
    $writer.Dispose()
    Write-Host "Записано строк: $total (кадров $frames, $([math]::Round($bytes / 1MB, 1)) МБ) -> $LogPath"
}
