# Сборка и прошивка пульта (Проект 2) через arduino-cli из Arduino IDE 2.
# Прошивка и Serial — через порт «UART» платы (мост USB-UART, GPIO43/44).
#   .\console\build.ps1 compile
#   .\console\build.ps1 upload  [-Port COM5]
#   .\console\build.ps1 monitor [-Port COM5]
#   .\console\build.ps1 flash   [-Port COM5]   # upload + monitor
#   .\console\build.ps1 ota                    # по Wi-Fi: P1 «Настройки» → «ОБНОВЛЕНИЕ» → ПУЛЬТ → OK
#                                              # (или кнопки 1+2 при включении пульта), ноутбук — к сети P2-update
param(
    [Parameter(Position = 0)]
    [ValidateSet('compile', 'upload', 'monitor', 'flash', 'ota')]
    [string]$Action = 'compile',
    [string]$Port,
    [string]$Ip = '192.168.4.1'   # адрес пульта в его точке доступа (для ota)
)

$ErrorActionPreference = 'Stop'

$Cli = "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
$Sketch = $PSScriptRoot
$BuildDir = Join-Path $PSScriptRoot 'build'

# ESP32-S3-DevKitC-1 N16R8. Нативный USB отдан TinyUSB (HID для Teyes, шаг 2),
# Serial = UART0 → порт «UART». PSRAM пульту не нужна.
$BoardOptions = @(
    'FlashSize=16M'
    'PartitionScheme=default'
    'PSRAM=disabled'
    'USBMode=default'    # USB-OTG (TinyUSB)
    'CDCOnBoot=default'  # Serial = UART0
    'UploadMode=default' # прошивка через UART0
    'CPUFreq=240'
) -join ','
$Fqbn = "esp32:esp32:esp32s3:$BoardOptions"

function Resolve-Port {
    if ($Port) { return $Port }
    $boards = & $Cli board list --format json | ConvertFrom-Json
    $ports = @($boards.detected_ports | Where-Object { $_.port.protocol -eq 'serial' } | ForEach-Object { $_.port.address })
    if ($ports.Count -eq 0) { throw 'Плата не найдена. Подключите порт «UART» или укажите -Port COMx' }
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
        & $Cli monitor -p (Resolve-Port) -c baudrate=115200
    }
    'flash' {
        & $PSCommandPath upload -Port $Port
        if ($LASTEXITCODE -eq 0) { & $PSCommandPath monitor -Port $Port }
    }
    'ota' {
        & $Cli compile --fqbn $Fqbn --build-path $BuildDir $Sketch
        if ($LASTEXITCODE -ne 0) { break }
        $bin = Join-Path $BuildDir 'console.ino.bin'
        # Пульт в режиме обновления? (страница загрузки на его точке доступа)
        & curl.exe -s -o NUL --max-time 5 "http://$Ip/"
        if ($LASTEXITCODE -ne 0) {
            throw "Пульт не отвечает на http://$Ip/. Включите режим обновления (P1 → ОБНОВЛЕНИЕ → ПУЛЬТ → OK) и подключите ноутбук к Wi-Fi P2-update"
        }
        Write-Host "Отправляю $bin ($([math]::Round((Get-Item $bin).Length / 1KB)) КБ) на http://$Ip/ ..."
        # dev=P2: P1 такую прошивку не примет
        & curl.exe -s --show-error --max-time 180 -F "firmware=@$bin" "http://$Ip/update?dev=P2"
    }
}
exit $LASTEXITCODE