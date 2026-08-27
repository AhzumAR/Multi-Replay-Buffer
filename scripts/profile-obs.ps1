[CmdletBinding()]
param(
    [int] $DurationSeconds = 60,

    [int] $IntervalSeconds = 1,

    [string] $Label = 'obs-profile',

    [string] $OutputDirectory = 'release/profiles'
)

$ErrorActionPreference = 'Stop'

if ($DurationSeconds -lt 2) {
    throw 'DurationSeconds must be at least 2.'
}

if ($IntervalSeconds -lt 1) {
    throw 'IntervalSeconds must be at least 1.'
}

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$OutputRoot = Join-Path $ProjectRoot $OutputDirectory
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$Timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$SafeLabel = $Label -replace '[^A-Za-z0-9_.-]', '-'
$CsvPath = Join-Path $OutputRoot "$Timestamp-$SafeLabel.csv"
$SummaryPath = Join-Path $OutputRoot "$Timestamp-$SafeLabel.summary.json"

$Process = Get-Process obs64 -ErrorAction SilentlyContinue |
    Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -ne 'OBS is already running' } |
    Select-Object -First 1

if (!$Process) {
    $Process = Get-Process obs64 -ErrorAction SilentlyContinue | Select-Object -First 1
}

if (!$Process) {
    throw 'OBS is not running. Start OBS, put it in the state you want to measure, then run this script.'
}

$ProcessorCount = [Environment]::ProcessorCount
$Samples = New-Object System.Collections.Generic.List[object]
$PreviousCpuSeconds = $Process.TotalProcessorTime.TotalSeconds
$PreviousTime = Get-Date
$EndTime = $PreviousTime.AddSeconds($DurationSeconds)

while ((Get-Date) -lt $EndTime) {
    Start-Sleep -Seconds $IntervalSeconds

    $Now = Get-Date
    $Current = Get-Process -Id $Process.Id -ErrorAction Stop
    $CpuSeconds = $Current.TotalProcessorTime.TotalSeconds
    $ElapsedSeconds = ($Now - $PreviousTime).TotalSeconds
    $CpuPercent = 0.0

    if ($ElapsedSeconds -gt 0) {
        $CpuPercent = (($CpuSeconds - $PreviousCpuSeconds) / ($ElapsedSeconds * $ProcessorCount)) * 100.0
    }

    $Sample = [PSCustomObject]@{
        Timestamp = $Now.ToString('o')
        Label = $Label
        ProcessId = $Current.Id
        CpuPercent = [Math]::Round($CpuPercent, 3)
        WorkingSetMB = [Math]::Round($Current.WorkingSet64 / 1MB, 3)
        PrivateMemoryMB = [Math]::Round($Current.PrivateMemorySize64 / 1MB, 3)
        Handles = $Current.HandleCount
        Threads = $Current.Threads.Count
    }

    $Samples.Add($Sample)
    $PreviousCpuSeconds = $CpuSeconds
    $PreviousTime = $Now
}

$Samples | Export-Csv -Path $CsvPath -NoTypeInformation

$Summary = [PSCustomObject]@{
    Label = $Label
    ProcessId = $Process.Id
    DurationSeconds = $DurationSeconds
    IntervalSeconds = $IntervalSeconds
    SampleCount = $Samples.Count
    AverageCpuPercent = [Math]::Round(($Samples | Measure-Object CpuPercent -Average).Average, 3)
    MaxCpuPercent = [Math]::Round(($Samples | Measure-Object CpuPercent -Maximum).Maximum, 3)
    AverageWorkingSetMB = [Math]::Round(($Samples | Measure-Object WorkingSetMB -Average).Average, 3)
    MaxWorkingSetMB = [Math]::Round(($Samples | Measure-Object WorkingSetMB -Maximum).Maximum, 3)
    AveragePrivateMemoryMB = [Math]::Round(($Samples | Measure-Object PrivateMemoryMB -Average).Average, 3)
    MaxPrivateMemoryMB = [Math]::Round(($Samples | Measure-Object PrivateMemoryMB -Maximum).Maximum, 3)
    CsvPath = $CsvPath
}

$Summary | ConvertTo-Json | Set-Content -Path $SummaryPath -Encoding UTF8
$Summary
