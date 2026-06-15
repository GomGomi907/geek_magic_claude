[CmdletBinding()]
param(
    [string]$Version = "1.0.0"
)

$ErrorActionPreference = "Stop"

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$distRoot = Join-Path $repoRoot "dist"
$releaseArtifactsDir = Join-Path $distRoot "release-artifacts"
$bundleName = "GeekMagic-Open-Firmware-$Version-release"
$bundleDir = Join-Path $releaseArtifactsDir $bundleName
$bundleZip = Join-Path $releaseArtifactsDir "$bundleName.zip"
$firmwareOutDir = Join-Path $bundleDir "firmware"
$desktopOutDir = Join-Path $bundleDir "desktop"
$docsOutDir = Join-Path $bundleDir "docs"
$configPath = Join-Path $repoRoot "data\config.json"
$hellocubicExamplePath = Join-Path $repoRoot "data\config-hellocubic.example"
$smartTvExamplePath = Join-Path $repoRoot "data\config-smartTV.example"
$firmwareBuildPath = Join-Path $repoRoot ".pio\build\esp12e\firmware.bin"
$littlefsBuildPath = Join-Path $repoRoot ".pio\build\esp12e\littlefs.bin"
$desktopPackageScript = Join-Path $repoRoot "tools\claude-usage-desktop\package.ps1"
$desktopSetupPath = Join-Path $releaseArtifactsDir "GeekMagicClaudeUsage-$Version-win-Setup.exe"
$desktopZipPath = Join-Path $distRoot "GeekMagicClaudeUsage-$Version-win.zip"
$checksumsPath = Join-Path $bundleDir "SHA256SUMS.txt"
$releaseNotesPath = Join-Path $bundleDir "RELEASE_NOTES.md"
$readmePath = Join-Path $bundleDir "README.md"

function Invoke-PlatformIo {
    param([string[]]$CliArgs)

    & py -m platformio @CliArgs
    if ($LASTEXITCODE -ne 0) {
        throw "PlatformIO failed: $($CliArgs -join ' ')"
    }
}

function Write-ReleaseConfig {
    param(
        [Parameter(Mandatory)]
        [string]$TemplatePath
    )

    $config = Get-Content $TemplatePath -Raw | ConvertFrom-Json
    $config.wifi_ssid = ""
    $config.wifi_password = ""
    $config.api_token = ""
    $config.claude_usage_layout = "B"

    $json = $config | ConvertTo-Json -Depth 8
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($configPath, $json + [Environment]::NewLine, $utf8NoBom)
}

function Copy-Artifact {
    param(
        [Parameter(Mandatory)]
        [string]$Source,
        [Parameter(Mandatory)]
        [string]$Destination
    )

    New-Item -ItemType Directory -Force -Path ([System.IO.Path]::GetDirectoryName($Destination)) | Out-Null
    Copy-Item -LiteralPath $Source -Destination $Destination -Force
}

$originalConfigExists = Test-Path $configPath
$originalConfigContent = if ($originalConfigExists) { Get-Content $configPath -Raw } else { $null }

try {
    New-Item -ItemType Directory -Force -Path $releaseArtifactsDir | Out-Null

    if (Test-Path $bundleDir) {
        Remove-Item -LiteralPath $bundleDir -Recurse -Force
    }
    if (Test-Path $bundleZip) {
        Remove-Item -LiteralPath $bundleZip -Force
    }

    New-Item -ItemType Directory -Force -Path $bundleDir | Out-Null
    New-Item -ItemType Directory -Force -Path $firmwareOutDir | Out-Null
    New-Item -ItemType Directory -Force -Path $desktopOutDir | Out-Null
    New-Item -ItemType Directory -Force -Path $docsOutDir | Out-Null

    $env:PLATFORMIO_CORE_DIR = Join-Path $repoRoot ".platformio-core"
    $env:PLATFORMIO_DISABLE_TELEMETRY = "yes"
    $env:GEEKMAGIC_PROJECT_VERSION = "v$Version"

    Write-ReleaseConfig -TemplatePath $hellocubicExamplePath
    Invoke-PlatformIo -CliArgs @("run")
    Invoke-PlatformIo -CliArgs @("run", "--target", "buildfs")

    Copy-Artifact -Source $firmwareBuildPath -Destination (Join-Path $firmwareOutDir "GeekMagic-Open-Firmware-$Version-firmware.bin")
    Copy-Artifact -Source $littlefsBuildPath -Destination (Join-Path $firmwareOutDir "GeekMagic-Open-Firmware-$Version-hellocubic-littlefs.bin")

    Write-ReleaseConfig -TemplatePath $smartTvExamplePath
    Invoke-PlatformIo -CliArgs @("run", "--target", "buildfs")
    Copy-Artifact -Source $littlefsBuildPath -Destination (Join-Path $firmwareOutDir "GeekMagic-Open-Firmware-$Version-smarttv-littlefs.bin")

    if ((-not (Test-Path -LiteralPath $desktopSetupPath)) -or (-not (Test-Path -LiteralPath $desktopZipPath))) {
        & powershell -ExecutionPolicy Bypass -File $desktopPackageScript -Version $Version
        if ($LASTEXITCODE -ne 0) {
            throw "Desktop package script failed"
        }
    } else {
        Write-Host "Reusing existing desktop package artifacts for version $Version"
    }

    Copy-Artifact -Source $desktopSetupPath -Destination (Join-Path $desktopOutDir ([System.IO.Path]::GetFileName($desktopSetupPath)))
    Copy-Artifact -Source $desktopZipPath -Destination (Join-Path $desktopOutDir ([System.IO.Path]::GetFileName($desktopZipPath)))
    Copy-Artifact -Source (Join-Path $repoRoot "tools\claude-usage-desktop\README.md") -Destination (Join-Path $desktopOutDir "README.md")

    Copy-Artifact -Source (Join-Path $repoRoot "readme.md") -Destination (Join-Path $docsOutDir "PROJECT_README.md")
    Copy-Artifact -Source (Join-Path $repoRoot "PRODUCT_MANUAL_KO.md") -Destination (Join-Path $docsOutDir "PRODUCT_MANUAL_KO.md")
    Copy-Artifact -Source (Join-Path $repoRoot "RESET_REFLASH_KO.md") -Destination (Join-Path $docsOutDir "RESET_REFLASH_KO.md")
    Copy-Artifact -Source (Join-Path $repoRoot "scripts\reflash-geekmagic.ps1") -Destination (Join-Path $docsOutDir "reflash-geekmagic.ps1")
    Copy-Artifact -Source $hellocubicExamplePath -Destination (Join-Path $docsOutDir "config-hellocubic.example")
    Copy-Artifact -Source $smartTvExamplePath -Destination (Join-Path $docsOutDir "config-smartTV.example")
    Copy-Artifact -Source (Join-Path $repoRoot "swagger.yml") -Destination (Join-Path $docsOutDir "swagger.yml")

    $releaseReadme = @"
# GeekMagic Open Firmware $Version

This bundle contains the final release artifacts for the GeekMagic Open Firmware project.

## Included

- `firmware/GeekMagic-Open-Firmware-$Version-firmware.bin`
- `firmware/GeekMagic-Open-Firmware-$Version-hellocubic-littlefs.bin`
- `firmware/GeekMagic-Open-Firmware-$Version-smarttv-littlefs.bin`
- `desktop/GeekMagicClaudeUsage-$Version-win-Setup.exe`
- `desktop/GeekMagicClaudeUsage-$Version-win.zip`
- `docs/PRODUCT_MANUAL_KO.md`
- `docs/RESET_REFLASH_KO.md`
- `docs/reflash-geekmagic.ps1`
- `docs/swagger.yml`

## Notes

- The firmware package uses blank Wi-Fi settings for first boot AP setup.
- The device now auto-generates an API token on first boot when `api_token` is empty.
- Use the model-matched LittleFS image for HelloCubic Lite or SmallTV-Ultra.
"@
    [System.IO.File]::WriteAllText($readmePath, $releaseReadme + [Environment]::NewLine, [System.Text.UTF8Encoding]::new($false))

    $releaseNotes = @"
# Release $Version

## Firmware

- AP-mode first-time Wi-Fi provisioning
- Conditional unauthenticated setup APIs in AP mode
- Auto-generated device API token when no token is preconfigured
- Secure storage survives normal uploads; full erase workflow documented

## Windows companion

- Start Menu shortcut installed at top level
- App launches after install
- Pairing now auto-starts login capture
- Login capture browser is brought to the foreground
- Capture success now waits for an authenticated Claude API response
"@
    [System.IO.File]::WriteAllText($releaseNotesPath, $releaseNotes + [Environment]::NewLine, [System.Text.UTF8Encoding]::new($false))

    $hashLines = Get-ChildItem -Path $bundleDir -Recurse -File |
        Sort-Object FullName |
        ForEach-Object {
            $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
            $relative = $_.FullName.Substring($bundleDir.Length).TrimStart('\')
            "$hash *$relative"
        }
    [System.IO.File]::WriteAllLines($checksumsPath, $hashLines, [System.Text.UTF8Encoding]::new($false))

    Compress-Archive -Path (Join-Path $bundleDir "*") -DestinationPath $bundleZip -Force

    Write-Host "Release bundle: $bundleDir"
    Write-Host "Release zip: $bundleZip"
}
finally {
    if ($originalConfigExists) {
        [System.IO.File]::WriteAllText($configPath, $originalConfigContent, [System.Text.UTF8Encoding]::new($false))
    } elseif (Test-Path $configPath) {
        Remove-Item -LiteralPath $configPath -Force
    }

    Remove-Item Env:GEEKMAGIC_PROJECT_VERSION -ErrorAction SilentlyContinue
}
