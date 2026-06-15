param(
    [string]$Version = "1.2.5"
)

$ErrorActionPreference = "Stop"

$sourceDir = $PSScriptRoot
$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $sourceDir "..\.."))
$distRoot = Join-Path $repoRoot "dist"
$releaseArtifactsDir = Join-Path $distRoot "release-artifacts"
$packageName = "GeekMagicClaudeUsage-$Version-win"
$packageDir = Join-Path $distRoot $packageName
$zipPath = Join-Path $distRoot "$packageName.zip"
$setupPath = Join-Path $releaseArtifactsDir "$packageName-Setup.exe"
$installerScriptPath = Join-Path $releaseArtifactsDir "$packageName-installer.nsi"
$trayProject = Join-Path $sourceDir "tray-exe\GeekMagicClaudeUsageTray.csproj"
$publishDir = Join-Path $sourceDir "tray-exe\bin\Release\net9.0-windows\win-x64\publish"
$trayExePath = Join-Path $publishDir "GeekMagicClaudeUsageTray.exe"
$nugetConfigPath = Join-Path $sourceDir "tray-exe\NuGet.Config"
$appIconPath = Join-Path $sourceDir "tray-exe\Assets\geekmagic-companion.ico"
$nsisPath = "C:\Program Files (x86)\NSIS\makensis.exe"

function Remove-PathIfExists {
    param(
        [Parameter(Mandatory)]
        [string]$Path
    )

    if (-not (Test-Path -LiteralPath $Path)) {
        return
    }

    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer) {
        Get-ChildItem -LiteralPath $Path -Force -Recurse -ErrorAction SilentlyContinue |
            Sort-Object FullName -Descending |
            ForEach-Object { $_.Attributes = 'Normal' }
        $item.Attributes = 'Normal'
        [System.IO.Directory]::Delete($Path, $true)
        return
    }

    $item.Attributes = 'Normal'
    [System.IO.File]::Delete($Path)
}

Remove-PathIfExists -Path $zipPath
Remove-PathIfExists -Path $setupPath
Remove-PathIfExists -Path $installerScriptPath
$env:APPDATA = Join-Path $repoRoot ".appdata"
$env:LOCALAPPDATA = Join-Path $repoRoot ".appdata\Local"
$env:DOTNET_CLI_HOME = Join-Path $repoRoot ".dotnet-home"
$env:DOTNET_SKIP_FIRST_TIME_EXPERIENCE = "1"
$env:DOTNET_CLI_TELEMETRY_OPTOUT = "1"
$env:NUGET_PACKAGES = Join-Path $repoRoot ".nuget\packages"

dotnet publish $trayProject `
    -c Release `
    -r win-x64 `
    --self-contained true `
    -p:PublishSingleFile=true `
    -p:EnableCompressionInSingleFile=true `
    -p:PublishTrimmed=false `
    -p:Version=$Version `
    -p:AssemblyVersion=$Version `
    -p:FileVersion=$Version `
    --configfile $nugetConfigPath

if (-not (Test-Path -LiteralPath $packageDir)) {
    [System.IO.Directory]::CreateDirectory($packageDir) | Out-Null
}
if (-not (Test-Path -LiteralPath $releaseArtifactsDir)) {
    [System.IO.Directory]::CreateDirectory($releaseArtifactsDir) | Out-Null
}

Copy-Item -LiteralPath $trayExePath -Destination (Join-Path $packageDir "GeekMagicClaudeUsageTray.exe") -Force
Copy-Item -LiteralPath (Join-Path $sourceDir "README.md") -Destination (Join-Path $packageDir "README.md") -Force
Copy-Item -LiteralPath (Join-Path $sourceDir "install.ps1") -Destination (Join-Path $packageDir "install.ps1") -Force

Compress-Archive -Path (Join-Path $packageDir "*") -DestinationPath $zipPath -Force

$installerTemplate = @'
Unicode true

!define APP_NAME "GeekMagic Claude Usage"
!define APP_ID "GeekMagicClaudeUsage"
!define APP_VERSION "__VERSION__"
!define DIST_DIR "__DIST_DIR__"
!define OUT_FILE "__OUT_FILE__"
!define APP_ICON "__APP_ICON__"

Name "${APP_NAME}"
OutFile "${OUT_FILE}"
InstallDir "$LOCALAPPDATA\Programs\${APP_ID}"
RequestExecutionLevel user
SetCompressor /SOLID lzma
ShowInstDetails show
ShowUninstDetails show
BrandingText "${APP_NAME} ${APP_VERSION}"
Icon "${APP_ICON}"
UninstallIcon "${APP_ICON}"

Page directory
Page instfiles

UninstPage uninstConfirm
UninstPage instfiles

Section "Install"
  SetShellVarContext current

  CreateDirectory "$INSTDIR"
  SetOutPath "$INSTDIR"

  Delete "$INSTDIR\GeekMagicClaudeUsageTray.exe"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\install.ps1"
  Delete "$INSTDIR\uninstall.exe"

  File "${DIST_DIR}\GeekMagicClaudeUsageTray.exe"
  File "${DIST_DIR}\README.md"
  File "${DIST_DIR}\install.ps1"

  WriteUninstaller "$INSTDIR\uninstall.exe"
  Delete "$SMPROGRAMS\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk"
  RMDir "$SMPROGRAMS\${APP_NAME}"
  CreateShortCut "$SMPROGRAMS\${APP_NAME}.lnk" "$INSTDIR\GeekMagicClaudeUsageTray.exe"

  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "Publisher" "GeekMagic"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "DisplayIcon" "$INSTDIR\GeekMagicClaudeUsageTray.exe"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}" "NoRepair" 1

  IfSilent skipLaunch
  ExecShell "" "$INSTDIR\GeekMagicClaudeUsageTray.exe"
skipLaunch:
SectionEnd

Section "Uninstall"
  SetShellVarContext current

  Delete "$SMPROGRAMS\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\${APP_NAME}.lnk"
  Delete "$SMPROGRAMS\${APP_NAME}\Uninstall ${APP_NAME}.lnk"
  RMDir "$SMPROGRAMS\${APP_NAME}"

  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP_ID}"

  Delete "$INSTDIR\GeekMagicClaudeUsageTray.exe"
  Delete "$INSTDIR\README.md"
  Delete "$INSTDIR\install.ps1"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
'@

$installerScript = $installerTemplate.Replace("__VERSION__", $Version)
$installerScript = $installerScript.Replace("__DIST_DIR__", $packageDir)
$installerScript = $installerScript.Replace("__OUT_FILE__", $setupPath)
$installerScript = $installerScript.Replace("__APP_ICON__", $appIconPath)
[System.IO.File]::WriteAllText($installerScriptPath, $installerScript, [System.Text.UTF8Encoding]::new($true))

if (-not (Test-Path $nsisPath)) {
    throw "NSIS not found: $nsisPath"
}

& $nsisPath $installerScriptPath

Write-Host "Tray exe: $trayExePath"
Write-Host "Package directory: $packageDir"
Write-Host "Package zip: $zipPath"
Write-Host "Installer script: $installerScriptPath"
Write-Host "Setup exe: $setupPath"
