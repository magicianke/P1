# Сборка и прошивка пульта (Проект 2) через arduino-cli из Arduino IDE 2.
# Прошивка и Serial — через порт «UART» платы (мост USB-UART, GPIO43/44).
#   .\console\build.ps1 compile
#   .\console\build.ps1 upload  [-Port COM5]
#   .\console\build.ps1 monitor [-Port COM5]
#   .\console\build.ps1 flash   [-Port COM5]   # upload + monitor
param(
    [Parameter(Position = 0)]
    [ValidateSet('compile', 'upload', 'monitor', 'flash')]
    [string]$Action = 'compile',
    [string]$Port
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
}
exit $LASTEXITCODE