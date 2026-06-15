param(
    [string]$OutputPath = (Join-Path $PSScriptRoot "..\include\claude\ClaudeNumericGlyphs.h"),
    [string]$FontFamily = "Bahnschrift SemiBold Condensed",
    [float]$FontSize = 44,
    [int]$GlyphWidth = 26,
    [int]$GlyphHeight = 52,
    [int]$GlyphSpacing = 1,
    [string]$Glyphs = "0123456789%-"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Drawing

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

$font = New-Object System.Drawing.Font($FontFamily, $FontSize, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
try {
    $builder = [System.Text.StringBuilder]::new()
    [void]$builder.AppendLine("// SPDX-License-Identifier: GPL-3.0-or-later")
    [void]$builder.AppendLine("#pragma once")
    [void]$builder.AppendLine("")
    [void]$builder.AppendLine("#include <Arduino.h>")
    [void]$builder.AppendLine("#include <pgmspace.h>")
    [void]$builder.AppendLine("")
    [void]$builder.AppendLine("namespace ClaudeNumericGlyphs {")
    [void]$builder.AppendLine("static constexpr int16_t WIDTH = $GlyphWidth;")
    [void]$builder.AppendLine("static constexpr int16_t HEIGHT = $GlyphHeight;")
    [void]$builder.AppendLine("static constexpr int16_t SPACING = $GlyphSpacing;")
    [void]$builder.AppendLine("")

    $valuesPerLine = 12
    for ($glyphIndex = 0; $glyphIndex -lt $Glyphs.Length; $glyphIndex++) {
        $ch = $Glyphs[$glyphIndex]
        $canvas = [System.Drawing.Bitmap]::new($GlyphWidth, $GlyphHeight, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        try {
            $graphics = [System.Drawing.Graphics]::FromImage($canvas)
            try {
                $graphics.Clear([System.Drawing.Color]::Black)
                $graphics.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::SingleBitPerPixelGridFit
                $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighSpeed
                $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBilinear
                $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality

                $format = [System.Drawing.StringFormat]::GenericTypographic
                $format.FormatFlags = [System.Drawing.StringFormatFlags]::NoClip
                $brush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::White)
                try {
                    $rect = [System.Drawing.RectangleF]::new(0, 0, $GlyphWidth, $GlyphHeight)
                    $size = $graphics.MeasureString([string]$ch, $font, $GlyphWidth, $format)
                    $x = [Math]::Floor(($GlyphWidth - $size.Width) / 2.0)
                    $y = [Math]::Floor(($GlyphHeight - $size.Height) / 2.0) - 1
                    $graphics.DrawString([string]$ch, $font, $brush, [float]$x, [float]$y, $format)
                }
                finally {
                    $brush.Dispose()
                    $format.Dispose()
                }
            }
            finally {
                $graphics.Dispose()
            }

            [void]$builder.AppendLine("static const uint16_t DATA_$glyphIndex[] PROGMEM = {")
            $pixels = New-Object System.Collections.Generic.List[string]
            for ($y = 0; $y -lt $GlyphHeight; $y++) {
                for ($x = 0; $x -lt $GlyphWidth; $x++) {
                    $rgb565 = Convert-ToRgb565 -Color $canvas.GetPixel($x, $y)
                    [void]$pixels.Add(("0x{0:X4}" -f $rgb565))
                }
            }
            for ($offset = 0; $offset -lt $pixels.Count; $offset += $valuesPerLine) {
                $sliceEnd = [Math]::Min($offset + $valuesPerLine - 1, $pixels.Count - 1)
                $lineValues = $pixels[$offset..$sliceEnd]
                $suffix = if ($sliceEnd -eq ($pixels.Count - 1)) { "" } else { "," }
                [void]$builder.AppendLine(("    {0}{1}" -f ($lineValues -join ", "), $suffix))
            }
            [void]$builder.AppendLine("};")
            [void]$builder.AppendLine("")
        }
        finally {
            $canvas.Dispose()
        }
    }

    [void]$builder.AppendLine("static inline const uint16_t* glyphData(char ch) {")
    [void]$builder.AppendLine("    switch (ch) {")
    for ($glyphIndex = 0; $glyphIndex -lt $Glyphs.Length; $glyphIndex++) {
        $ch = $Glyphs[$glyphIndex]
        $escaped = switch ($ch) {
            "'" { "\\'" }
            "%" { "%" }
            "-" { "-" }
            default { [string]$ch }
        }
        [void]$builder.AppendLine(("        case '{0}': return DATA_{1};" -f $escaped, $glyphIndex))
    }
    [void]$builder.AppendLine("        default: return nullptr;")
    [void]$builder.AppendLine("    }")
    [void]$builder.AppendLine("}")
    [void]$builder.AppendLine("}  // namespace ClaudeNumericGlyphs")

    [System.IO.File]::WriteAllText($resolvedOutput, $builder.ToString(), [System.Text.Encoding]::ASCII)
    Write-Host "Wrote $resolvedOutput"
    Write-Host "Font: $FontFamily"
    Write-Host "Glyph canvas: ${GlyphWidth}x${GlyphHeight}"
    Write-Host "Glyphs: $Glyphs"
}
finally {
    $font.Dispose()
}
