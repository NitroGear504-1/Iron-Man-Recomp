function Inventory([string]$Path) {
    $base=(Resolve-Path -LiteralPath $Path).ProviderPath
    $root=Get-Item -LiteralPath $base -Force
    if($root.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Linked root: $base"}
    $items=@(Get-ChildItem -LiteralPath $base -Force -Recurse | Sort-Object FullName)
    foreach($item in $items){
        if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Linked input: $($item.FullName)"}
        if(!$item.PSIsContainer){
            [ordered]@{path=[IO.Path]::GetRelativePath($base,$item.FullName); sha256=(Get-FileHash -LiteralPath $item.FullName).Hash}
        }
    }
}

function Fingerprint([object[]]$Files) {
    $json=ConvertTo-Json -InputObject $Files -Depth 5 -Compress
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($json)))
}

function Copy-Profile([string]$Source,[string]$Destination) {
    if($Source){
        $Source=(Resolve-Path -LiteralPath $Source).ProviderPath
        $target=[IO.Path]::GetFullPath($Destination)
        if($target -eq $Source -or $target.StartsWith(
            $Source.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase)){
            throw 'The starting profile cannot contain its disposable copy.'
        }
        $null=Inventory $Source
    }
    $null=New-Item -ItemType Directory -Path $Destination
    if(!$Source){return}
    Get-ChildItem -LiteralPath $Source -Force | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination $Destination -Recurse -Force
    }
}
