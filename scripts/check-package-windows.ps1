[CmdletBinding()]
param(
    [string] $PackagePath = 'release/multi-replay-buffer-0.1.0-windows-x64.zip'
)

$ErrorActionPreference = 'Stop'

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$ResolvedPackagePath = if ([System.IO.Path]::IsPathRooted($PackagePath)) {
    $PackagePath
} else {
    Join-Path $ProjectRoot $PackagePath
}

if (!(Test-Path -LiteralPath $ResolvedPackagePath)) {
    throw "Package not found: $ResolvedPackagePath"
}

$RequiredEntries = @(
    'multi-replay-buffer/bin/64bit/multi-replay-buffer.dll',
    'multi-replay-buffer/data/locale/en-US.ini'
)

$Entries = tar -tf $ResolvedPackagePath

foreach ($Entry in $RequiredEntries) {
    if ($Entries -notcontains $Entry) {
        throw "Package is missing required entry: $Entry"
    }
}

[PSCustomObject]@{
    PackagePath = $ResolvedPackagePath
    EntryCount = $Entries.Count
    ContainsDll = $Entries -contains $RequiredEntries[0]
    ContainsLocale = $Entries -contains $RequiredEntries[1]
    Status = 'OK'
}

