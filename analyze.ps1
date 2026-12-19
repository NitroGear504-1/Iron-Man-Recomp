param(
    [string]$File,
    [int]$CropLeft,
    [int]$CropTop,
    [int]$CropRight,
    [int]$CropBottom
)

function Load-Ppm {
    param([string]$Path)
    $bytes = [IO.File]::ReadAllBytes($Path)
    $header = [Text.Encoding]::ASCII.GetString($bytes, 0, 256)
    if ($header -match "^P6\s+(\d+)\s+(\d+)\s+(\d+)\s") {
        $w = [int]$matches[1]
        $h = [int]$matches[2]
        $off = $matches[0].Length
        return @{ Data=$bytes; Width=$w; Height=$h; Offset=$off }
    }
    throw "Invalid PPM header"
}

function Analyze-Image {
    param(
        [byte[]]$Data,
        [int]$Width,
        [int]$Height,
        [int]$Offset,
        [int]$CropLeft,
        [int]$CropTop,
        [int]$CropRight,
        [int]$CropBottom
    )

    $pixels = 0
    $sumL = 0.0; $sumR = 0.0; $sumG = 0.0; $sumB = 0.0
    $clipWhite = 0; $nearWhite = 0; $deepShadow = 0
    $lumaHist = @(0,0,0,0,0,0,0,0)
    $lumaValues = [System.Collections.Generic.List[double]]::new()

    for ($y = $CropTop; $y -lt $CropBottom; $y++) {
        for ($x = $CropLeft; $x -lt $CropRight; $x++) {
            $idx = $Offset + 3 * ($y * $Width + $x)
            $r = $Data[$idx]
            $g = $Data[$idx+1]
            $b = $Data[$idx+2]
            $l = 0.2126 * $r + 0.7152 * $g + 0.0722 * $b
            $sumL += $l; $sumR += $r; $sumG += $g; $sumB += $b
            $lumaValues.Add($l)
            if ($r -eq 255 -and $g -eq 255 -and $b -eq 255) { $clipWhite++ }
            if ($l -gt 200) { $nearWhite++ }
            if ($l -lt 30) { $deepShadow++ }
            $bin = [Math]::Min(7, [Math]::Floor($l / 32))
            $lumaHist[$bin]++
            $pixels++
        }
    }

    $lumaValues.Sort()
    $p50 = $lumaValues[[Math]::Floor($pixels * 0.5)]
    $p95 = $lumaValues[[Math]::Floor($pixels * 0.95)]
    $p99 = $lumaValues[[Math]::Floor($pixels * 0.99)]

    $histStr = $lumaHist -join ", "

    return @{
        Pixels = $pixels
        MeanLuma = $sumL / $pixels
        MeanR = $sumR / $pixels
        MeanG = $sumG / $pixels
        MeanB = $sumB / $pixels
        ClipWhitePct = $clipWhite / $pixels * 100
        NearWhitePct = $nearWhite / $pixels * 100
        DeepShadowPct = $deepShadow / $pixels * 100
        LumaHist = $histStr
        P50 = $p50
        P95 = $p95
        P99 = $p99
    }
}

$img = Load-Ppm $File
$w = $img.Width; $h = $img.Height

Write-Host "=== $File (${w}x${h}) ==="

# Full frame
$full = Analyze-Image $img.Data $w $h $img.Offset 0 0 $w $h
Write-Host "FULL FRAME:"
Write-Host ("  Pixels: {0}" -f $full.Pixels)
Write-Host ("  Mean Luma: {0:F2}  Mean R: {1:F2} G: {2:F2} B: {3:F2}" -f $full.MeanLuma, $full.MeanR, $full.MeanG, $full.MeanB)
Write-Host ("  Clip White (255,255,255): {0:F2}%" -f $full.ClipWhitePct)
Write-Host ("  Near White (luma>200):    {0:F2}%" -f $full.NearWhitePct)
Write-Host ("  Deep Shadow (luma<30):    {0:F2}%" -f $full.DeepShadowPct)
Write-Host ("  Luma Hist (8x32):         [{0}]" -f $full.LumaHist)
Write-Host ("  P50: {0:F1}  P95: {1:F1}  P99: {2:F1}" -f $full.P50, $full.P95, $full.P99)

# Central 50% crop
$cl = [int]($CropLeft)
$ct = [int]($CropTop)
$cr = [int]($CropRight)
$cb = [int]($CropBottom)
$crop = Analyze-Image $img.Data $w $h $img.Offset $cl $ct $cr $cb
Write-Host "CENTRAL 50% CROP (x{$cl}..{$cr}, y{$ct}..{$cb}):"
Write-Host ("  Pixels: {0}" -f $crop.Pixels)
Write-Host ("  Mean Luma: {0:F2}  Mean R: {1:F2} G: {2:F2} B: {3:F2}" -f $crop.MeanLuma, $crop.MeanR, $crop.MeanG, $crop.MeanB)
Write-Host ("  Clip White (255,255,255): {0:F2}%" -f $crop.ClipWhitePct)
Write-Host ("  Near White (luma>200):    {0:F2}%" -f $crop.NearWhitePct)
Write-Host ("  Deep Shadow (luma<30):    {0:F2}%" -f $crop.DeepShadowPct)
Write-Host ("  Luma Hist (8x32):         [{0}]" -f $crop.LumaHist)
Write-Host ("  P50: {0:F1}  P95: {1:F1}  P99: {2:F1}" -f $crop.P50, $crop.P95, $crop.P99)

$full, $crop