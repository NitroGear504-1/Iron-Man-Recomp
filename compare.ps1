param(
    [string]$FileA,
    [string]$FileB
)

function Load-Ppm {
    param([string]$Path)
    $bytes = [IO.File]::ReadAllBytes($Path)
    $header = [Text.Encoding]::ASCII.GetString($bytes, 0, 128)
    if ($header -match "^P6\s+(\d+)\s+(\d+)\s+(\d+)\s") {
        $w = [int]$matches[1]
        $h = [int]$matches[2]
        $off = $matches[0].Length
        return @{ Data=$bytes; Width=$w; Height=$h; Offset=$off }
    }
    throw "Invalid PPM header"
}

$A = Load-Ppm $FileA
$B = Load-Ppm $FileB

$w = $A.Width; $h = $A.Height
$pixels = [long]$w * $h

$sumA = 0.0; $sumB = 0.0; $diffSum = 0.0
$diffCount = 0; $maxDiff = 0

for ($i = 0; $i -lt $pixels; $i++) {
    $ja = $A.Offset + 3 * $i
    $jb = $B.Offset + 3 * $i
    $la = 0.2126 * $A.Data[$ja] + 0.7152 * $A.Data[$ja+1] + 0.0722 * $A.Data[$ja+2]
    $lb = 0.2126 * $B.Data[$jb] + 0.7152 * $B.Data[$jb+1] + 0.0722 * $B.Data[$jb+2]
    $sumA += $la; $sumB += $lb
    $dr = [Math]::Abs($A.Data[$ja] - $B.Data[$jb])
    $dg = [Math]::Abs($A.Data[$ja+1] - $B.Data[$jb+1])
    $db = [Math]::Abs($A.Data[$ja+2] - $B.Data[$jb+2])
    $d = ($dr + $dg + $db) / 3
    $diffSum += $d
    if ($d -gt 10) { $diffCount++ }
    if ($d -gt $maxDiff) { $maxDiff = $d }
}

$meanA = $sumA / $pixels
$meanB = $sumB / $pixels
$ratio = $meanB / $meanA
$meanDiff = $diffSum / $pixels
$pctDiff = $diffCount / $pixels

Write-Host "A: $($A.Width)x$($A.Height) meanLuma=$($meanA.ToString('F2'))"
Write-Host "B: $($B.Width)x$($B.Height) meanLuma=$($meanB.ToString('F2'))"
Write-Host "Ratio: $($ratio.ToString('F3'))"
Write-Host "MeanAbsDiff: $($meanDiff.ToString('F2'))"
Write-Host "Pixels>10: $diffCount ($($pctDiff.ToString('P2')))"
Write-Host "MaxDiff: $maxDiff"