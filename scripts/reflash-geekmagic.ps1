[CmdletBinding()]
param(
    [ValidateSet("hellocubic", "smarttv")]
    [string]$Model = "hellocubic",

    [string]$Port,

    [string]$Token,

    [string]$WifiSsid = "",

    [string]$WifiPassword = "",

    [ValidateRange(9600, 921600)]
    [int]$Baud = 115200,

    [switch]$RecoveryHeadless,

    [switch]$ListPorts,

    [switch]$BuildOnly
)

$ErrorActionPreference = "Stop"

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$configPath = Join-Path $repoRoot "data\config.json"
$coreDir = Join-Path $repoRoot ".platformio-core"
$firmwarePath = Join-Path $repoRoot ".pio\build\esp12e\firmware.bin"
$littlefsPath = Join-Path $repoRoot ".pio\build\esp12e\littlefs.bin"
$script:EspToolCommand = $null
$script:EspToolArgs = @()

function New-ApiToken {
    $bytes = New-Object byte[] 24
    $rng = [System.Security.Cryptography.RandomNumberGenerator]::Create()
    try {
        $rng.GetBytes($bytes)
    } finally {
        $rng.Dispose()
    }

    return ($bytes | ForEach-Object { $_.ToString("x2") }) -join ""
}

function Resolve-EspTool {
    if ($null -ne $script:EspToolCommand) {
        return
    }

    try {
        & py -m esptool version *> $null
        if ($LASTEXITCODE -eq 0) {
            $script:EspToolCommand = "py"
            $script:EspToolArgs = @("-m", "esptool")
            return
        }
    } catch {
    }

    $bundledEspTool = Join-Path $coreDir "packages\tool-esptoolpy\esptool.py"
    if (Test-Path $bundledEspTool) {
        $script:EspToolCommand = "py"
        $script:EspToolArgs = @($bundledEspTool)
        return
    }

    throw "esptool is not available. Install it with 'py -m pip install esptool' or run PlatformIO once to populate .platformio-core\\packages\\tool-esptoolpy."
}

function Assert-Tooling {
    $null = & py -m platformio --version
    if ($LASTEXITCODE -ne 0) {
        throw "PlatformIO is not available via 'py -m platformio'"
    }

    Resolve-EspTool
    $null = & $script:EspToolCommand @($script:EspToolArgs + @("version"))
    if ($LASTEXITCODE -ne 0) {
        throw "esptool is not available"
    }
}

function Invoke-PlatformIo {
    param([string[]]$CliArgs)

    & py -m platformio @CliArgs
    if ($LASTEXITCODE -ne 0) {
        throw "PlatformIO failed: $($CliArgs -join ' ')"
    }
}

function Invoke-EspTool {
    param([string[]]$CliArgs)

    Resolve-EspTool
    & $script:EspToolCommand @($script:EspToolArgs + $CliArgs)
    if ($LASTEXITCODE -ne 0) {
        throw "esptool failed: $($CliArgs -join ' ')"
    }
}

function Write-ConfigJson {
    param(
        [string]$SelectedModel,
        [string]$SelectedToken,
        [string]$SelectedSsid,
        [string]$SelectedPassword
    )

    $exampleName = if ($SelectedModel -eq "smarttv") {
        "config-smartTV.example"
    } else {
        "config-hellocubic.example"
    }

    $examplePath = Join-Path $repoRoot ("data\" + $exampleName)
    $config = Get-Content $examplePath -Raw | ConvertFrom-Json
    $config.wifi_ssid = $SelectedSsid
    $config.wifi_password = $SelectedPassword
    $config.api_token = $SelectedToken

    $json = $config | ConvertTo-Json -Depth 8
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($configPath, $json + [Environment]::NewLine, $utf8NoBom)
}

function Show-Ports {
    $ports = [System.IO.Ports.SerialPort]::GetPortNames() | Sort-Object
    if ($ports.Count -eq 0) {
        Write-Host "No serial ports detected."
        return
    }

    Write-Host "Detected serial ports:"
    $ports | ForEach-Object { Write-Host (" - " + $_) }
}

Set-Location $repoRoot
New-Item -ItemType Directory -Force -Path $coreDir | Out-Null
$env:PLATFORMIO_CORE_DIR = $coreDir

if ($RecoveryHeadless) {
    $buildFlags = @()
    if (-not [string]::IsNullOrWhiteSpace($env:PLATFORMIO_BUILD_FLAGS)) {
        $buildFlags += $env:PLATFORMIO_BUILD_FLAGS
    }
    $buildFlags += "-DGEEKMAGIC_HEADLESS_RECOVERY=1"
    $env:PLATFORMIO_BUILD_FLAGS = ($buildFlags -join " ")
}

Assert-Tooling

if ($ListPorts) {
    Show-Ports
    return
}

if ([string]::IsNullOrWhiteSpace($Token)) {
    $Token = New-ApiToken
}

Write-ConfigJson -SelectedModel $Model -SelectedToken $Token -SelectedSsid $WifiSsid -SelectedPassword $WifiPassword

Write-Host ("Config written: " + $configPath)
Write-Host ("Model: " + $Model)
Write-Host ("API token: " + $Token)
if ($RecoveryHeadless) {
    Write-Host "Recovery mode: headless display disabled"
}

Invoke-PlatformIo -CliArgs @("run")
Invoke-PlatformIo -CliArgs @("run", "--target", "buildfs")

Write-Host ("Firmware: " + $firmwarePath)
Write-Host ("LittleFS: " + $littlefsPath)

if ($BuildOnly -or [string]::IsNullOrWhiteSpace($Port)) {
    Write-Host ""
    Write-Host "Build complete. Re-run with -Port COMx to erase and flash."
    return
}

Write-Host ""
Write-Host "Serial wiring:"
Write-Host " - Adapter GND -> board GND"
Write-Host " - Adapter TX  -> board RX"
Write-Host " - Adapter RX  -> board TX"
Write-Host " - Adapter 3V3 -> board 3V3"
Write-Host " - Tie board GPIO0/Flash to GND for bootloader entry"
Write-Host ""
Write-Host "Bootloader entry:"
Write-Host " 1. Keep GPIO0 tied to GND"
Write-Host " 2. Press RESET or power-cycle the board"
Write-Host " 3. Press Enter below"
Read-Host | Out-Null

Invoke-EspTool -CliArgs @(
    "--chip", "esp8266",
    "--port", $Port,
    "--baud", $Baud,
    "--before", "no-reset",
    "--after", "no-reset",
    "erase_flash"
)

Invoke-EspTool -CliArgs @(
    "--chip", "esp8266",
    "--port", $Port,
    "--baud", $Baud,
    "--before", "no-reset",
    "--after", "no-reset",
    "write_flash",
    "0x0", $firmwarePath,
    "0x200000", $littlefsPath
)

Write-Host ""
Write-Host "Flash complete."
Write-Host " - Remove GPIO0 from GND"
Write-Host " - Press RESET or power-cycle once"
Write-Host " - If Wi-Fi is blank, connect to AP SSID 'GeekMagic' / password '$str0ngPa`$`$w0rd'"
Write-Host (" - API token: " + $Token)
