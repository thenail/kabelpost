# Draws the Store package's logos (packaging\store\Images) from the app's
# icon, so they always match it. Run again whenever the icon changes.
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$root = Split-Path $PSScriptRoot
$icon = Join-Path $root 'src\Kabelpost\Assets\Kabelpost.ico'
$out = Join-Path $root 'packaging\store\Images'
New-Item -ItemType Directory -Force $out | Out-Null

# The largest image in the .ico - PNG-compressed, which only WPF's decoder
# reads - then scaled down with high quality.
Add-Type -AssemblyName PresentationCore, WindowsBase
$stream = [System.IO.File]::OpenRead($icon)
$decoder = [System.Windows.Media.Imaging.BitmapDecoder]::Create($stream, 'PreservePixelFormat', 'OnLoad')
$frame = $decoder.Frames | Sort-Object PixelWidth -Descending | Select-Object -First 1
$stream.Dispose()
$encoder = New-Object System.Windows.Media.Imaging.PngBitmapEncoder
$encoder.Frames.Add([System.Windows.Media.Imaging.BitmapFrame]::Create($frame))
$memory = New-Object System.IO.MemoryStream
$encoder.Save($memory)
$bitmap = [System.Drawing.Bitmap]::FromStream($memory)
foreach ($item in @(@('Square150x150Logo.png', 150), @('Square44x44Logo.png', 44), @('StoreLogo.png', 50))) {
    $size = $item[1]
    $image = New-Object System.Drawing.Bitmap $size, $size
    $g = [System.Drawing.Graphics]::FromImage($image)
    $g.InterpolationMode = 'HighQualityBicubic'
    $g.SmoothingMode = 'HighQuality'
    $g.PixelOffsetMode = 'HighQuality'
    $g.DrawImage($bitmap, 0, 0, $size, $size)
    $g.Dispose()
    $image.Save((Join-Path $out $item[0]), [System.Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose()
}
"logos written to $out"
