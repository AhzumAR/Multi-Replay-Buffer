[CmdletBinding()]
param(
    [ValidateSet('x64')]
    [string] $Target = 'x64',

    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'RelWithDebInfo'
)

$ErrorActionPreference = 'Stop'

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$ReleaseRoot = Join-Path $ProjectRoot 'release'
$InstallRoot = Join-Path $ReleaseRoot $Configuration
$BuildDir = Join-Path $ProjectRoot "build_$Target"
$BuildSpec = Get-Content -Path (Join-Path $ProjectRoot 'buildspec.json') -Raw | ConvertFrom-Json
$OutputName = "$($BuildSpec.name)-$($BuildSpec.version)-windows-$Target"
$OutputPath = Join-Path $ReleaseRoot "$OutputName.zip"

if (!(Test-Path -LiteralPath $BuildDir)) {
    throw "Build directory '$BuildDir' does not exist. Run: cmake --preset windows-$Target"
}

if (Test-Path -LiteralPath $InstallRoot) {
    Remove-Item -LiteralPath $InstallRoot -Recurse -Force
}

New-Item -ItemType Directory -Path $InstallRoot | Out-Null

cmake --build --preset "windows-$Target" --config $Configuration
cmake --install $BuildDir --config $Configuration --prefix $InstallRoot

$ObsDepsRoot = Join-Path $ProjectRoot ".deps/obs-deps-2025-07-11-$Target"
$FfmpegSourceDirectory = Join-Path $ObsDepsRoot 'bin'
if (!(Test-Path -LiteralPath (Join-Path $FfmpegSourceDirectory 'ffmpeg.exe'))) {
    throw "FFmpeg executable not found: $(Join-Path $FfmpegSourceDirectory 'ffmpeg.exe')"
}

$FfmpegTargetDirectory = Join-Path $InstallRoot "$($BuildSpec.name)/data/bin"
New-Item -ItemType Directory -Path $FfmpegTargetDirectory -Force | Out-Null
Get-ChildItem -LiteralPath $FfmpegSourceDirectory -File |
    Where-Object { $_.Name -eq 'ffmpeg.exe' -or $_.Extension -eq '.dll' } |
    Copy-Item -Destination $FfmpegTargetDirectory -Force

$FfmpegLicenseSource = Join-Path $ObsDepsRoot 'licenses/FFmpeg'
if (Test-Path -LiteralPath $FfmpegLicenseSource) {
    $FfmpegLicenseTarget = Join-Path $InstallRoot "$($BuildSpec.name)/data/licenses/FFmpeg"
    New-Item -ItemType Directory -Path $FfmpegLicenseTarget -Force | Out-Null
    Copy-Item -Path (Join-Path $FfmpegLicenseSource '*') -Destination $FfmpegLicenseTarget -Recurse -Force
}

if (Test-Path -LiteralPath $OutputPath) {
    Remove-Item -LiteralPath $OutputPath -Force
}

Compress-Archive -Path (Join-Path $InstallRoot '*') -DestinationPath $OutputPath -CompressionLevel Optimal -Force

Write-Host "Created $OutputPath"
