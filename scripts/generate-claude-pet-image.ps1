param(
    [string]$SourcePath = (Join-Path $PSScriptRoot "..\dist\mockups\assets\claude-pet\20693344_proof.png"),
    [string]$OutputPath = (Join-Path $PSScriptRoot "..\data\gif\claude_single.gif"),
    [int]$ScaleDivisor = 8
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Drawing

if (-not (Test-Path -LiteralPath $SourcePath)) {
    throw "Missing source image: $SourcePath"
}

$source = [System.Drawing.Bitmap]::new($SourcePath)
try {
    $width = [int][Math]::Max(1, [Math]::Round($source.Width / [double]$ScaleDivisor))
    $height = [int][Math]::Max(1, [Math]::Round($source.Height / [double]$ScaleDivisor))

    $canvas = [System.Drawing.Bitmap]::new($width, $height, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    try {
        $graphics = [System.Drawing.Graphics]::FromImage($canvas)
        try {
            $graphics.Clear([System.Drawing.Color]::FromArgb(0x00, 0x00, 0x00))
            $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
            $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
            $graphics.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceOver
            $graphics.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality

            $dest = [System.Drawing.Rectangle]::new(0, 0, $width, $height)
            $srcRect = [System.Drawing.Rectangle]::new(0, 0, $source.Width, $source.Height)
            $graphics.DrawImage($source, $dest, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
        }
        finally {
            $graphics.Dispose()
        }

        $resolvedOutputDir = (Resolve-Path (Split-Path -Parent $OutputPath)).Path
        $resolvedOutput = Join-Path $resolvedOutputDir (Split-Path -Leaf $OutputPath)
        $canvas.Save($resolvedOutput, [System.Drawing.Imaging.ImageFormat]::Gif)

        Write-Host "Wrote $resolvedOutput"
        Write-Host "Image size: ${width}x${height}"
        Write-Host "GIF bytes: $((Get-Item -LiteralPath $resolvedOutput).Length)"
    }
    finally {
        $canvas.Dispose()
    }
}
finally {
    $source.Dispose()
}
