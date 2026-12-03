# Обновление по Wi-Fi обеих плат одной командой: P1, затем пульт.
#
# Порядок:
#   1. На P1: «Настройки» → «ОБНОВЛЕНИЕ» → крутилкой «< ОБА >» → OK
#      (P1 поднимает сеть P1-update, пульт — P2-update; режим живёт 10 минут).
#   2. На ноутбуке: .\tools\ota_all.ps1
#
# Скрипт собирает обе прошивки, сам подключает Wi-Fi ноутбука к P1-update и заливает P1,
# потом к P2-update и заливает пульт, затем возвращает ноутбук в прежнюю сеть.
# Сети и пароли берутся из src/board_config.h и console/src/board_config.h (kOtaSsid, kOtaPassword);
# при первом запуске они сохраняются в Windows как профили Wi-Fi (подключение вручную, не автоматически).
#
#   .\tools\ota_all.ps1               # собрать и залить обе
#   .\tools\ota_all.ps1 -NoCompile    # залить уже собранные build\P1.ino.bin и console\build\console.ino.bin
#   .\tools\ota_all.ps1 -Only P1      # только одну плату (P1 или P2)
param(
    [switch]$NoCompile,
    [ValidateSet('', 'P1', 'P2')]
    [string]$Only = '',
    [string]$Ip = '192.168.4.1'
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent

# Значение constexpr-строки из board_config.h
function Get-CfgString([string]$file, [string]$name) {
    $m = Select-String -Path $file -Pattern "$name\s*=\s*`"([^`"]+)`"" -Encoding UTF8 | Select-Object -First 1
    if (-not $m) { throw "Не найден $name в $file" }
    return $m.Matches[0].Groups[1].Value
}

$Boards = @(
    [pscustomobject]@{
        Dev = 'P1'; Name = 'P1'
        Script = Join-Path $Root 'build.ps1'
        Bin = Join-Path $Root 'build\P1.ino.bin'
        Cfg = Join-Path $Root 'src\board_config.h'
    }
    [pscustomobject]@{
        Dev = 'P2'; Name = 'пульт'
        Script = Join-Path $Root 'console\build.ps1'
        Bin = Join-Path $Root 'console\build\console.ino.bin'
        Cfg = Join-Path $Root 'console\src\board_config.h'
    }
) | Where-Object { -not $Only -or $_.Dev -eq $Only }

foreach ($b in $Boards) {
    $b | Add-Member Ssid (Get-CfgString $b.Cfg 'kOtaSsid')
    $b | Add-Member Password (Get-CfgString $b.Cfg 'kOtaPassword')
}

# Текущая сеть ноутбука, чтобы вернуться в неё в конце
function Get-CurrentSsid {
    $line = netsh wlan show interfaces | Where-Object { $_ -match '^\s*SSID\s*:\s*(.+)$' } | Select-Object -First 1
    if ($line -and $line -match '^\s*SSID\s*:\s*(.+)$') { return $Matches[1].Trim() }
    return $null
}

# Профиль Wi-Fi Windows для точки доступа платы (WPA2-PSK, без автоподключения)
function Set-WifiProfile([string]$ssid, [string]$password) {
    $xml = @"
<?xml version="1.0"?>
<WLANProfile xmlns="http://www.microsoft.com/networking/WLAN/profile/v1">
  <name>$ssid</name>
  <SSIDConfig><SSID><name>$ssid</name></SSID></SSIDConfig>
  <connectionType>ESS</connectionType>
  <connectionMode>manual</connectionMode>
  <MSM><security>
    <authEncryption><authentication>WPA2PSK</authentication><encryption>AES</encryption><useOneX>false</useOneX></authEncryption>
    <sharedKey><keyType>passPhrase</keyType><protected>false</protected><keyMaterial>$password</keyMaterial></sharedKey>
  </security></MSM>
</WLANProfile>
"@
    $tmp = Join-Path $env:TEMP "p1-ota-$ssid.xml"
    Set-Content -Path $tmp -Value $xml -Encoding UTF8
    try {
        netsh wlan add profile filename="$tmp" user=current | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Не удалось сохранить профиль Wi-Fi $ssid" }
    } finally {
        Remove-Item $tmp -ErrorAction SilentlyContinue
    }
}

# Подключиться к сети платы и дождаться её веб-страницы
function Connect-Board([string]$ssid, [int]$timeoutSec = 45) {
    Write-Host "Подключаюсь к Wi-Fi $ssid ..."
    $deadline = (Get-Date).AddSeconds($timeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ((Get-CurrentSsid) -ne $ssid) {
            netsh wlan connect name="$ssid" | Out-Null
            Start-Sleep -Seconds 3
        }
        & curl.exe -s -o NUL --max-time 3 "http://$Ip/"
        if ($LASTEXITCODE -eq 0 -and (Get-CurrentSsid) -eq $ssid) { return $true }
        Start-Sleep -Seconds 2
    }
    return $false
}

$prevSsid = Get-CurrentSsid
$results = [ordered]@{}

# 1. Сборка — до подключения к платам: в это время у ноутбука ещё есть обычная сеть
if (-not $NoCompile) {
    foreach ($b in $Boards) {
        Write-Host "=== Сборка: $($b.Name) ==="
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $b.Script compile
        if ($LASTEXITCODE -ne 0) { throw "Сборка $($b.Name) не удалась" }
    }
}
foreach ($b in $Boards) { if (-not (Test-Path $b.Bin)) { throw "Нет файла $($b.Bin): соберите без -NoCompile" } }

# 2. Заливка по очереди: каждая плата — своя сеть, у обеих адрес $Ip
try {
    foreach ($b in $Boards) {
        Write-Host "=== Обновление: $($b.Name) ($($b.Ssid)) ==="
        Set-WifiProfile $b.Ssid $b.Password
        if (-not (Connect-Board $b.Ssid)) {
            $results[$b.Name] = "нет сети $($b.Ssid) — режим обновления не включён или истёк"
            Write-Host $results[$b.Name] -ForegroundColor Red
            continue
        }
        $kb = [math]::Round((Get-Item $b.Bin).Length / 1KB)
        Write-Host "Отправляю $($b.Bin) ($kb КБ) ..."
        # dev — защита от заливки прошивки не в ту плату
        $answer = & curl.exe -s --show-error --max-time 180 -F "firmware=@$($b.Bin)" "http://$Ip/update?dev=$($b.Dev)" 2>&1
        $answer = ($answer | Out-String).Trim()
        Write-Host $answer
        $results[$b.Name] = if ($answer -like 'OK*') { 'обновлён' } else { "ошибка: $answer" }
    }
} finally {
    # 3. Вернуть ноутбук в прежнюю сеть
    if ($prevSsid -and ($Boards.Ssid -notcontains $prevSsid)) {
        Write-Host "Возвращаю Wi-Fi: $prevSsid"
        netsh wlan connect name="$prevSsid" | Out-Null
    } else {
        netsh wlan disconnect | Out-Null
    }
}

Write-Host ''
Write-Host '=== Итог ==='
$failed = $false
foreach ($k in $results.Keys) {
    $ok = $results[$k] -eq 'обновлён'
    if (-not $ok) { $failed = $true }
    Write-Host ("{0,-6} {1}" -f $k, $results[$k]) -ForegroundColor ($(if ($ok) { 'Green' } else { 'Red' }))
}
if ($failed) { exit 1 }
exit 0
