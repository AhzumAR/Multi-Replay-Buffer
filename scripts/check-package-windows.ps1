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
    'multi-replay-buffer/data/locale/en-US.ini',
    'multi-replay-buffer/data/bin/ffmpeg.exe',
    'multi-replay-buffer/data/bin/avcodec-61.dll',
    'multi-replay-buffer/data/bin/avformat-61.dll',
    'multi-replay-buffer/data/bin/avutil-59.dll'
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
    ContainsFfmpeg = $Entries -contains $RequiredEntries[2]
    ContainsFfmpegDlls = ($Entries -contains $RequiredEntries[3]) -and
        ($Entries -contains $RequiredEntries[4]) -and
        ($Entries -contains $RequiredEntries[5])
    Status = 'OK'
}
