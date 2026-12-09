# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 NitroGear504
param(
    [Parameter(Mandatory)][string]$OriginalTimeline,
    [Parameter(Mandatory)][string]$OptimizedTimeline,
    [Parameter(Mandatory)][long]$OriginalFirstFrame,
    [Parameter(Mandatory)][long]$OriginalLastFrame,
    [Parameter(Mandatory)][long]$OptimizedFirstFrame,
    [Parameter(Mandatory)][long]$OptimizedLastFrame
)
$ErrorActionPreference='Stop'
function Percentile($Values,[double]$Fraction){
    $sorted=@($Values | Sort-Object)
    $rank=[Math]::Max(0,[Math]::Ceiling($Fraction*$sorted.Count)-1)
    $sorted[$rank]
}
function Measure-Window($Path,$First,$Last,$Label){
    if($First -ge $Last){throw 'Select a nonempty matched gameplay window.'}
    $rows=@(Import-Csv -LiteralPath $Path | Where-Object {
        [long]$_.frame -ge $First -and [long]$_.frame -le $Last -and
        [double]::IsFinite([double]$_.interval_ms) -and [double]$_.interval_ms -gt 0
    })
    if($rows.Count -lt 100){throw 'Select at least 100 valid frame intervals per window.'}
    $ms=@($rows | ForEach-Object {[double]$_.interval_ms})
    [pscustomobject]@{
        Build=$Label; Frames=$ms.Count
        FPS=[Math]::Round(1000*$ms.Count/($ms | Measure-Object -Sum).Sum,2)
        MedianMs=(Percentile $ms 0.5); P95Ms=(Percentile $ms 0.95); P99Ms=(Percentile $ms 0.99)
        FramesOver33ms=@($ms | Where-Object {$_ -gt 33.333}).Count
    }
}
Measure-Window $OriginalTimeline $OriginalFirstFrame $OriginalLastFrame 'Original functions'
Measure-Window $OptimizedTimeline $OptimizedFirstFrame $OptimizedLastFrame 'Private optimized'
