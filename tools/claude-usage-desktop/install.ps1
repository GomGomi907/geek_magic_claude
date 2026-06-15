param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\GeekMagicClaudeUsage"),
    [switch]$Launch,
    [switch]$NoLaunch
)

$ErrorActionPreference = "Stop"

$appName = "GeekMagic Claude Usage"
$sourceDir = $PSScriptRoot
$installDir = [System.IO.Path]::GetFullPath($InstallDir)
$startMenuProgramsDir = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs"
$startMenuShortcut = Join-Path $startMenuProgramsDir "$appName.lnk"
$legacyStartMenuDir = Join-Path $startMenuProgramsDir $appName
$legacyStartMenuShortcut = Join-Path $legacyStartMenuDir "$appName.lnk"

function Remove-IfExists {
    param(
        [Parameter(Mandatory)]
        [string]$Path,
        [switch]$Recurse
    )

    if (-not (Test-Path -LiteralPath $Path)) {
        return
    }

    $removeArgs = @{
        LiteralPath = $Path
        Force = $true
        ErrorAction = "Stop"
    }

    if ($Recurse) {
        $removeArgs["Recurse"] = $true
    }

    Remove-Item @removeArgs
}

New-Item -ItemType Directory -Force -Path $installDir | Out-Null

$items = @(
    "GeekMagicClaudeUsageTray.exe",
    "README.md"
)

foreach ($item in $items) {
    $source = Join-Path $sourceDir $item
    if (Test-Path $source) {
        Copy-Item -Path $source -Destination (Join-Path $installDir $item) -Force
    }
}

New-Item -ItemType Directory -Force -Path $startMenuProgramsDir | Out-Null
$shell = New-Object -ComObject WScript.Shell
Remove-IfExists -Path $legacyStartMenuShortcut
Remove-IfExists -Path $legacyStartMenuDir -Recurse
Remove-IfExists -Path $startMenuShortcut
$shortcut = $shell.CreateShortcut($startMenuShortcut)
$shortcut.TargetPath = (Join-Path $installDir "GeekMagicClaudeUsageTray.exe")
$shortcut.WorkingDirectory = $installDir
$shortcut.Description = "GeekMagic Claude Usage"
$shortcut.Save()

Write-Host "Installed $appName"
Write-Host "Install directory: $installDir"
Write-Host "Start Menu shortcut: $startMenuShortcut"

$shouldLaunch = $true
if ($PSBoundParameters.ContainsKey("Launch")) {
    $shouldLaunch = [bool]$Launch
}
if ($NoLaunch) {
    $shouldLaunch = $false
}

if ($shouldLaunch) {
    Start-Process -FilePath (Join-Path $installDir "GeekMagicClaudeUsageTray.exe")
}
