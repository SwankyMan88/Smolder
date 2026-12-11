# Draw the Smolder flame icon and save it as:
#   smolder.svg  - for the VS Code extension
#   smolder.png  - 256x256
#   smolder.ico  - for Windows (16, 24, 32, 48, 64, 256 pixels)
# The shapes are listed once below and drawn into every format.

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$dir = $PSScriptRoot

# Each shape: a start point and cubic curves (c1x c1y c2x c2y x y),
# in a 256 x 256 box, with a gradient from top color to bottom color.
$shapes = @(
    @{  # outer flame
        start = @(128, 12)
        curves = @(
            @(150, 66, 214, 98, 210, 166),
            @(206, 222, 168, 246, 128, 246),
            @(88, 246, 50, 222, 46, 166),
            @(43, 124, 70, 96, 92, 70),
            @(94, 104, 106, 120, 120, 124),
            @(108, 86, 112, 46, 128, 12)
        )
        top = 'FFB300'; bottom = 'E64A19'
    },
    @{  # inner flame
        start = @(130, 108)
        curves = @(
            @(150, 146, 178, 168, 172, 202),
            @(168, 230, 150, 240, 128, 240),
            @(106, 240, 88, 230, 86, 202),
            @(84, 172, 112, 150, 130, 108)
        )
        top = 'FFF59D'; bottom = 'FFCA28'
    }
)

# ---- SVG ----

$svg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">' + "`n<defs>`n"
for ($i = 0; $i -lt $shapes.Count; $i++) {
    $s = $shapes[$i]
    $svg += "<linearGradient id=`"g$i`" x1=`"0`" y1=`"0`" x2=`"0`" y2=`"1`">" +
            "<stop offset=`"0`" stop-color=`"#$($s.top)`"/>" +
            "<stop offset=`"1`" stop-color=`"#$($s.bottom)`"/></linearGradient>`n"
}
$svg += "</defs>`n"
for ($i = 0; $i -lt $shapes.Count; $i++) {
    $s = $shapes[$i]
    $d = "M$($s.start -join ' ')"
    foreach ($c in $s.curves) { $d += " C$($c -join ' ')" }
    $svg += "<path d=`"$d Z`" fill=`"url(#g$i)`"/>`n"
}
$svg += "</svg>`n"
[IO.File]::WriteAllText((Join-Path $dir 'smolder.svg'), $svg)

# ---- bitmaps ----

function Get-Color($hex) {
    [Drawing.Color]::FromArgb(255,
        [Convert]::ToInt32($hex.Substring(0, 2), 16),
        [Convert]::ToInt32($hex.Substring(2, 2), 16),
        [Convert]::ToInt32($hex.Substring(4, 2), 16))
}

# Draw the icon at one size and return it as PNG bytes.
function Get-Png($size) {
    $bmp = New-Object Drawing.Bitmap($size, $size, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([Drawing.Color]::Transparent)
    $g.ScaleTransform($size / 256.0, $size / 256.0)

    foreach ($s in $shapes) {
        $path = New-Object Drawing.Drawing2D.GraphicsPath
        $x = $s.start[0]; $y = $s.start[1]
        foreach ($c in $s.curves) {
            $path.AddBezier([single]$x, [single]$y, [single]$c[0], [single]$c[1],
                            [single]$c[2], [single]$c[3], [single]$c[4], [single]$c[5])
            $x = $c[4]; $y = $c[5]
        }
        $path.CloseFigure()
        $rect = $path.GetBounds()
        $brush = New-Object Drawing.Drawing2D.LinearGradientBrush($rect,
            (Get-Color $s.top), (Get-Color $s.bottom),
            [Drawing.Drawing2D.LinearGradientMode]::Vertical)
        $g.FillPath($brush, $path)
        $brush.Dispose()
        $path.Dispose()
    }
    $g.Dispose()

    $ms = New-Object IO.MemoryStream
    $bmp.Save($ms, [Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    return ,$ms.ToArray()
}

[IO.File]::WriteAllBytes((Join-Path $dir 'smolder.png'), (Get-Png 256))

# ---- ICO: a header, one 16-byte entry per size, then the PNG images ----

$sizes = @(16, 24, 32, 48, 64, 256)
$images = @($sizes | ForEach-Object { ,(Get-Png $_) })

$ms = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter($ms)
$w.Write([uint16]0)              # reserved
$w.Write([uint16]1)              # type: icon
$w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $n = $sizes[$i] % 256          # 256 is written as 0
    $w.Write([byte]$n)             # width
    $w.Write([byte]$n)             # height
    $w.Write([byte]0)              # palette size
    $w.Write([byte]0)              # reserved
    $w.Write([uint16]1)            # color planes
    $w.Write([uint16]32)           # bits per pixel
    $w.Write([uint32]$images[$i].Length)
    $w.Write([uint32]$offset)
    $offset += $images[$i].Length
}
foreach ($img in $images) { $w.Write($img) }
$w.Flush()
[IO.File]::WriteAllBytes((Join-Path $dir 'smolder.ico'), $ms.ToArray())

Write-Host "wrote smolder.svg, smolder.png, smolder.ico in $dir"
