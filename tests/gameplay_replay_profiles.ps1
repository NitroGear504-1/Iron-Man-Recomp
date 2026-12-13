$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot '../scripts/GameplayReplayProfile.ps1')

$root=Join-Path ([IO.Path]::GetTempPath()) ('ironman-grd-profile-'+[Guid]::NewGuid().ToString('N'))
$seed=Join-Path $root 'seed'
$initial=Join-Path $root 'initial'
$first=Join-Path $root 'first'
$second=Join-Path $root 'second'
try {
    $null=New-Item -ItemType Directory -Path $seed -Force
    Set-Content -LiteralPath (Join-Path $seed 'profile.bin') -Value 'seed'
    $identity=Fingerprint @(Inventory $seed)
    Copy-Profile $seed $initial
    Copy-Profile $initial $first
    Set-Content -LiteralPath (Join-Path $first 'profile.bin') -Value 'runtime writes only here'
    Copy-Profile $initial $second
    foreach($path in $seed,$initial,$second) {
        if((Fingerprint @(Inventory $path)) -ne $identity) { throw "Unexpected write to $path" }
    }
    if((Fingerprint @(Inventory $first)) -eq $identity) { throw 'Mutation was not detected' }
    $blocked=$false
    try { Copy-Profile $seed (Join-Path $seed 'nested') }
    catch { $blocked=$_.Exception.Message -like '*cannot contain its disposable copy*' }
    if(!$blocked) { throw 'A nested work profile was accepted' }
} finally {
    if(Test-Path -LiteralPath $root) {
        $resolved=(Resolve-Path -LiteralPath $root).ProviderPath
        if($resolved -eq $root -and
           [IO.Path]::GetFileName($resolved) -match '^ironman-grd-profile-[0-9a-f]{32}$'){
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}
