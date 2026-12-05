# SPDX-License-Identifier: GPL-3.0-or-later
# Run on Windows after changing the mobile brand mark. No build-time dependency.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$source = Split-Path -Parent $PSScriptRoot
$androidNamespace = 'http://schemas.android.com/apk/res/android'
[xml]$vector = Get-Content -Raw -LiteralPath (Join-Path $source 'android/app/src/main/res/drawable/ic_cine.xml')
[xml]$theme = Get-Content -Raw -LiteralPath (Join-Path $source 'android/app/src/main/res/values/themes.xml')
$background = ($theme.resources.color | Where-Object { $_.name -eq 'launcher_background' }).InnerText
if ($vector.vector.GetAttribute('viewportWidth', $androidNamespace) -ne '32' -or
    $vector.vector.GetAttribute('viewportHeight', $androidNamespace) -ne '32') {
    throw 'Update the desktop layout for the new Android icon viewport.'
}
$paths = foreach ($path in $vector.vector.path) {
    $data = $path.GetAttribute('pathData', $androidNamespace)
    # The brand mark contains closed polygons. Reject unsupported commands.
    if ($data -cnotmatch '^M[-\d.,\s]+(?:L[-\d.,\s]+)+Z$') { throw "Unsupported icon path: $data" }
    $points = foreach ($point in [regex]::Matches($data, '[ML](-?[\d.]+),(-?[\d.]+)')) {
        [System.Drawing.PointF]::new(
            [float]::Parse($point.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture),
            [float]::Parse($point.Groups[2].Value, [Globalization.CultureInfo]::InvariantCulture))
    }
    [pscustomobject]@{ Color = $path.GetAttribute('fillColor', $androidNamespace); Data = $data; Points = [System.Drawing.PointF[]]$points }
}

function New-AppBitmap([int]$size) {
    $large = [System.Drawing.Bitmap]::new($size * 4, $size * 4)
    $graphics = [System.Drawing.Graphics]::FromImage($large)
    $tile = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $brush = [System.Drawing.SolidBrush]::new([System.Drawing.ColorTranslator]::FromHtml($background))
    try {
        $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $graphics.ScaleTransform($size * 4 / 32.0, $size * 4 / 32.0)
        $tile.AddArc(0, 0, 14, 14, 180, 90)
        $tile.AddArc(18, 0, 14, 14, 270, 90)
        $tile.AddArc(18, 18, 14, 14, 0, 90)
        $tile.AddArc(0, 18, 14, 14, 90, 90)
        $tile.CloseFigure()
        $graphics.FillPath($brush, $tile)
        # Center the mobile mark (bounds x=2..25) on the desktop launcher tile.
        $graphics.TranslateTransform(2.5, 0)
        foreach ($path in $paths) {
            $brush.Color = [System.Drawing.ColorTranslator]::FromHtml($path.Color)
            $graphics.FillPolygon($brush, $path.Points)
        }
        $bitmap = [System.Drawing.Bitmap]::new($size, $size)
        $scaled = [System.Drawing.Graphics]::FromImage($bitmap)
        try {
            $scaled.CompositingMode = [System.Drawing.Drawing2D.CompositingMode]::SourceCopy
            $scaled.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $scaled.DrawImage($large, 0, 0, $size, $size)
        } finally { $scaled.Dispose() }
        return $bitmap
    } finally {
        $brush.Dispose()
        $tile.Dispose()
        $graphics.Dispose()
        $large.Dispose()
    }
}

$svgPaths = ($paths | ForEach-Object { '    <path fill="{0}" d="{1}" />' -f $_.Color, $_.Data }) -join "`n"
$svg = @"
<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64" viewBox="0 0 32 32">
  <!-- Generated from Android ic_cine.xml by tools/generate-app-icons.ps1. -->
  <rect width="32" height="32" rx="7" fill="$background" />
  <g transform="translate(2.5 0)">
$svgPaths
  </g>
</svg>
"@
[System.IO.File]::WriteAllText((Join-Path $source 'app/resources/icons/cine-encoder.svg'), $svg.Replace("`r`n", "`n") + "`n", [System.Text.UTF8Encoding]::new($false))
$png = New-AppBitmap 64
try { $png.Save((Join-Path $source 'app/resources/icons/cine-encoder.png'), [System.Drawing.Imaging.ImageFormat]::Png) }
finally { $png.Dispose() }

# Include native sizes for title bars, taskbars, Explorer and high-DPI shortcuts.
$sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
$frames = foreach ($size in $sizes) {
    $bitmap = New-AppBitmap $size
    $stream = [System.IO.MemoryStream]::new()
    try {
        $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
        [pscustomobject]@{ Size = $size; Data = $stream.ToArray() }
    } finally { $stream.Dispose(); $bitmap.Dispose() }
}
$file = [System.IO.File]::Create((Join-Path $source 'app/resources/icons/cine-encoder.ico'))
$writer = [System.IO.BinaryWriter]::new($file)
try {
    $writer.Write([uint16]0)
    $writer.Write([uint16]1)
    $writer.Write([uint16]$frames.Count)
    $offset = 6 + 16 * $frames.Count
    foreach ($frame in $frames) {
        $dimension = if ($frame.Size -eq 256) { 0 } else { $frame.Size }
        $writer.Write([byte]$dimension)
        $writer.Write([byte]$dimension)
        $writer.Write([uint16]0)
        $writer.Write([uint16]1)
        $writer.Write([uint16]32)
        $writer.Write([uint32]$frame.Data.Length)
        $writer.Write([uint32]$offset)
        $offset += $frame.Data.Length
    }
    foreach ($frame in $frames) { $writer.Write([byte[]]$frame.Data) }
} finally { $writer.Dispose() }
Write-Host 'Updated app/resources/icons/cine-encoder.svg, app/resources/icons/cine-encoder.png and app/resources/icons/cine-encoder.ico from the mobile icon.'
