# Generates src/viewer/velo.ico: the VELO diamond mark on a dark rounded tile.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$out = Join-Path $PSScriptRoot '..\src\viewer\velo.ico'
$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$mint = [System.Drawing.ColorTranslator]::FromHtml('#c4f783')
$tile = [System.Drawing.ColorTranslator]::FromHtml('#11171b')

$images = foreach ($s in $sizes) {
    $bmp = [System.Drawing.Bitmap]::new($s, $s, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $g.PixelOffsetMode = 'HighQuality'
    $g.Clear([System.Drawing.Color]::Transparent)

    # Rounded tile
    $r = [float]($s * 0.22)
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $w = [float]($s - 1)
    $path.AddArc(0, 0, 2 * $r, 2 * $r, 180, 90)
    $path.AddArc($w - 2 * $r, 0, 2 * $r, 2 * $r, 270, 90)
    $path.AddArc($w - 2 * $r, $w - 2 * $r, 2 * $r, 2 * $r, 0, 90)
    $path.AddArc(0, $w - 2 * $r, 2 * $r, 2 * $r, 90, 90)
    $path.CloseFigure()
    $g.FillPath([System.Drawing.SolidBrush]::new($tile), $path)

    # Diamond: a rounded square rotated 45 degrees, plus the dot at its top corner.
    $c = $s / 2.0
    $half = [float]($s * 0.24)
    $g.TranslateTransform([float]$c, [float]$c)
    $g.RotateTransform(45)
    $pen = [System.Drawing.Pen]::new($mint, [float][Math]::Max(1.25, $s * 0.085))
    $d = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $rr = [float]($half * 0.45)
    $d.AddArc(-$half, -$half, $rr, $rr, 180, 90)
    $d.AddArc($half - $rr, -$half, $rr, $rr, 270, 90)
    $d.AddArc($half - $rr, $half - $rr, $rr, $rr, 0, 90)
    $d.AddArc(-$half, $half - $rr, $rr, $rr, 90, 90)
    $d.CloseFigure()
    $g.DrawPath($pen, $d)
    $dot = [float]([Math]::Max(1.5, $s * 0.075))
    $g.FillEllipse([System.Drawing.SolidBrush]::new($mint), [float]($half * 0.42 - $dot), [float](-$half * 0.42 - $dot), 2 * $dot, 2 * $dot)
    $g.Dispose()

    $ms = [System.IO.MemoryStream]::new()
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    [pscustomobject]@{ Size = $s; Bytes = $ms.ToArray() }
}

# ICO container with PNG-compressed entries (supported since Windows Vista).
$fs = [System.IO.File]::Create($out)
$bw = [System.IO.BinaryWriter]::new($fs)
$bw.Write([uint16]0); $bw.Write([uint16]1); $bw.Write([uint16]$images.Count)
$offset = 6 + 16 * $images.Count
foreach ($img in $images) {
    $dim = if ($img.Size -ge 256) { 0 } else { $img.Size }
    $bw.Write([byte]$dim); $bw.Write([byte]$dim); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([uint16]1); $bw.Write([uint16]32)
    $bw.Write([uint32]$img.Bytes.Length); $bw.Write([uint32]$offset)
    $offset += $img.Bytes.Length
}
foreach ($img in $images) { $bw.Write($img.Bytes) }
$bw.Dispose()
Write-Host "Wrote $out"
