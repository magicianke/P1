# Сборка и прошивка через arduino-cli из Arduino IDE 2.
#   .\build.ps1 compile
#   .\build.ps1 upload  [-Port COM5]
#   .\build.ps1 monitor [-Port COM5]
#   .\build.ps1 flash   [-Port COM5]   # upload + monitor
#   .\build.ps1 chipinfo [-Port COM5]  # узнать размер flash и наличие PSRAM
#   .\build.ps1 ota                    # по Wi-Fi: на P1 «Настройки» → «ОБНОВЛЕНИЕ» → P1 → OK,
#                                      # ноутбук подключить к сети P1-update, затем эта команда
# Тестовые скетчи из tests/<имя>/ — тот же набор действий с ключом -Test:
#   .\build.ps1 flash -Test led_strip -Port COM3
param(
    [Parameter(Position = 0)]
    [ValidateSet('compile', 'upload', 'monitor', 'flash', 'chipinfo', 'ota')]
    [string]$Action = 'compile',
    [string]$Port,
    [string]$Test,
    [string]$Ip = '192.168.4.1'   # адрес платы в её точке доступа (для ota)
)

$ErrorActionPreference = 'Stop'

$Cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
if ($Test) {
    $Sketch = Join-Path $PSScriptRoot "tests\$Test"
    if (-not (Test-Path (Join-Path $Sketch "$Test.ino"))) { throw "Тестовый скетч не найден: tests\$Test\$Test.ino" }
    $BuildDir = Join-Path $PSScriptRoot "build\tests\$Test"
} else {
    $Sketch = $PSScriptRoot
    $BuildDir = Join-Path $PSScriptRoot 'build'
}

# Модуль ESP32-S3-DevKitC-1 N16R8: 16 МБ flash, 8 МБ OPI PSRAM (см. docs/hardware.md).
$BoardOptions = @(
    'FlashSize=16M'
    'PartitionScheme=app3M_fat9M_16MB'
    'PSRAM=opi'
    'USBMode=hwcdc'
    'CDCOnBoot=cdc'      # Serial = нативный USB (порт "USB" на плате)
    'CPUFreq=240'
) -join ','
$Fqbn = "esp32:esp32:esp32s3:$BoardOptions"

function Resolve-Port {
    if ($Port) { return $Port }
    $boards = & $Cli board list --format json | ConvertFrom-Json
    $ports = @($boards.detected_ports | Where-Object { $_.port.protocol -eq 'serial' } | ForEach-Object { $_.port.address })
    if ($ports.Count -eq 0) { throw 'Плата не найдена. Подключите её или укажите -Port COMx' }
    if ($ports.Count -gt 1) { Write-Host "Найдено несколько портов: $($ports -join ', '). Беру $($ports[0])" }
    return $ports[0]
}

switch ($Action) {
    'compile' {
        & $Cli compile --fqbn $Fqbn --build-path $BuildDir --warnings default $Sketch
    }
    'upload' {
        $p = Resolve-Port
        & $Cli compile --fqbn $Fqbn --build-path $BuildDir $Sketch
        if ($LASTEXITCODE -eq 0) { & $Cli upload --fqbn $Fqbn --input-dir $BuildDir -p $p $Sketch }
    }
    'monitor' {
        & $Cli monitor -p (Resolve-Port) -c baudrate=2000000
    }
    'flash' {
        & $PSCommandPath upload -Port $Port -Test $Test
        if ($LASTEXITCODE -eq 0) { & $PSCommandPath monitor -Port $Port }
    }
    'chipinfo' {
        $esptool = Get-ChildItem "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools\esptool_py" -Recurse -Filter esptool.exe |
            Sort-Object { [version]$_.Directory.Name } | Select-Object -Last 1
        & $esptool.FullName --port (Resolve-Port) flash-id
    }
    'ota' {
        if ($Test) { throw 'ota — только для основной прошивки P1' }
        & $Cli compile --fqbn $Fqbn --build-path $BuildDir $Sketch
        if ($LASTEXITCODE -ne 0) { break }
        $bin = Join-Path $BuildDir 'P1.ino.bin'
        # Плата в режиме обновления? (страница загрузки на её точке доступа)
        & curl.exe -s -o NUL --max-time 5 "http://$Ip/"
        if ($LASTEXITCODE -ne 0) {
            throw "P1 не отвечает на http://$Ip/. Включите на P1 «Настройки» → «ОБНОВЛЕНИЕ» → P1 → OK и подключите ноутбук к Wi-Fi P1-update"
        }
        Write-Host "Отправляю $bin ($([math]::Round((Get-Item $bin).Length / 1KB)) КБ) на http://$Ip/ ..."
        # dev=P1: пульт такую прошивку не примет
        & curl.exe -s --show-error --max-time 180 -F "firmware=@$bin" "http://$Ip/update?dev=P1"
    }
}
exit $LASTEXITCODE
