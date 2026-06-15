param(
    [string[]]$SourcePaths = @(),
    [string]$AssetsDir = (Join-Path $PSScriptRoot "..\dist\mockups\assets\claude-pet"),
    [string]$OutputPath = (Join-Path $PSScriptRoot "..\include\claude\ClaudePetBitmap.h"),
    [int]$TargetWidth = 92,
    [int]$TargetHeight = 75,
    [int]$BackgroundR = 0x00,
    [int]$BackgroundG = 0x00,
    [int]$BackgroundB = 0x00,
    [int]$AlphaThreshold = 8
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Drawing

if ($SourcePaths.Count -eq 0) {
    $SourcePaths = Get-ChildItem -LiteralPath $AssetsDir -Filter '*_proof.png' |
        Sort-Object Name |
        Select-Object -First 1 -ExpandProperty FullName
}

if ($SourcePaths.Count -eq 0) {
    throw "No source images found"
}

function Get-ContentBounds {
    param(
        [System.Drawing.Bitmap]$Bitmap,
        [int]$Threshold
    )

    $minX = $Bitmap.Width
    $minY = $Bitmap.Height
    $maxX = -1
    $maxY = -1

    for ($y = 0; $y -lt $Bitmap.Height; $y++) {
        for ($x = 0; $x -lt $Bitmap.Width; $x++) {
            $pixel = $Bitmap.GetPixel($x, $y)
            if ($pixel.A -gt $Threshold) {
                if ($x -lt $minX) { $minX = $x }
                if ($y -lt $minY) { $minY = $y }
                if ($x -gt $maxX) { $maxX = $x }
                if ($y -gt $maxY) { $maxY = $y }
            }
        }
    }

    if ($maxX -lt $minX -or $maxY -lt $minY) {
        return [System.Drawing.Rectangle]::new(0, 0, $Bitmap.Width, $Bitmap.Height)
    }

    return [System.Drawing.Rectangle]::new($minX, $minY, ($maxX - $minX + 1), ($maxY - $minY + 1))
}

function Convert-ToRgb565 {
    param([System.Drawing.Color]$Color)

    return (($Color.R -band 0xF8) -shl 8) -bor (($Color.G -band 0xFC) -shl 3) -bor (($Color.B -band 0xF8) -shr 3)
}

$outputDir = Split-Path -Parent $OutputPath
if (-not (Test-Path -LiteralPath $outputDir)) {
    New-Item -ItemType Directory -Path $outputDir | Out-Null
}
$resolvedOutputDir = (Resolve-Path $outputDir).Path
$resolvedOutput = Join-Path $resolvedOutputDir (Split-Path -Leaf $OutputPath)

$images = New-Object System.Collections.Generic.List[object]

foreach ($sourcePath in $SourcePaths) {
    if (-not (Test-Path -LiteralPath $sourcePath)) {
        throw "Missing source image: $sourcePath"
    }

    $source = [System.Drawing.Bitmap]::new($sourcePath)
    try {
        $bounds = Get-ContentBounds -Bitmap $source -Threshold $AlphaThreshold
        $scale = [Math]::Min($TargetWidth / [double]$bounds.Width, $TargetHeight / [double]$bounds.Height)
        $drawWidth = [int][Math]::Max(1, [Math]::Round($bounds.Width * $scale))
        $drawHeight = [int][Math]::Max(1, [Math]::Round($bounds.Height * $scale))
        $drawX = [int][Math]::Floor(($TargetWidth - $drawWidth) / 2.0)
        $drawY = [int][Math]::Max(0, ($TargetHeight - $drawHeight))

        $canvas = [System.Drawing.Bitmap]::new($TargetWidth, $TargetHeight, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            $graphics = [System.Drawing.Graphics]::FromImage($canvas)
            try {
                $graphics.Clear([System.Drawing.Color]::FromArgb($BackgroundR, $BackgroundG, $BackgroundB))
                $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBilinear
                $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
                $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
                $graphics.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
                $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality

                $dest = [System.Drawing.Rectangle]::new($drawX, $drawY, $drawWidth, $drawHeight)
                $graphics.DrawImage($source, $dest, $bounds, [System.Drawing.GraphicsUnit]::Pixel)
            }
            finally {
                $graphics.Dispose()
            }

            $pixels = New-Object System.Collections.Generic.List[string]
            for ($y = 0; $y -lt $TargetHeight; $y++) {
                for ($x = 0; $x -lt $TargetWidth; $x++) {
                    $rgb565 = Convert-ToRgb565 -Color $canvas.GetPixel($x, $y)
                    [void]$pixels.Add(("0x{0:X4}" -f $rgb565))
                }
            }

            [void]$images.Add([pscustomobject]@{
                Name = [System.IO.Path]::GetFileNameWithoutExtension($sourcePath)
                Data = $pixels
            })
        }
        finally {
            $canvas.Dispose()
        }
    }
    finally {
        $source.Dispose()
    }
}

$builder = [System.Text.StringBuilder]::new()
[void]$builder.AppendLine("// SPDX-License-Identifier: GPL-3.0-or-later")
[void]$builder.AppendLine("#pragma once")
[void]$builder.AppendLine("")
[void]$builder.AppendLine("#include <Arduino.h>")
[void]$builder.AppendLine("#include <pgmspace.h>")
[void]$builder.AppendLine("")
[void]$builder.AppendLine("namespace ClaudePetBitmap {")
[void]$builder.AppendLine("static constexpr int16_t WIDTH = $TargetWidth;")
[void]$builder.AppendLine("static constexpr int16_t HEIGHT = $TargetHeight;")
[void]$builder.AppendLine("")

$image = $images[0]
$valuesPerLine = 12
[void]$builder.AppendLine("static const uint16_t DATA[] PROGMEM = {")
for ($offset = 0; $offset -lt $image.Data.Count; $offset += $valuesPerLine) {
    $sliceEnd = [Math]::Min($offset + $valuesPerLine - 1, $image.Data.Count - 1)
    $lineValues = $image.Data[$offset..$sliceEnd]
    $suffix = if ($sliceEnd -eq ($image.Data.Count - 1)) { "" } else { "," }
    [void]$builder.AppendLine(("    {0}{1}" -f ($lineValues -join ", "), $suffix))
}
[void]$builder.AppendLine("};")
[void]$builder.AppendLine("}  // namespace ClaudePetBitmap")

[System.IO.File]::WriteAllText($resolvedOutput, $builder.ToString(), [System.Text.Encoding]::ASCII)

$pixelCount = $TargetWidth * $TargetHeight
Write-Host "Wrote $resolvedOutput"
Write-Host "Canvas size: ${TargetWidth}x${TargetHeight}"
Write-Host "Frames: $($images.Count)"
Write-Host "Pixels per frame: $pixelCount"
