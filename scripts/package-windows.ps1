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

if (Test-Path -LiteralPath $OutputPath) {
    Remove-Item -LiteralPath $OutputPath -Force
}

Compress-Archive -Path (Join-Path $InstallRoot '*') -DestinationPath $OutputPath -CompressionLevel Optimal -Force

Write-Host "Created $OutputPath"
