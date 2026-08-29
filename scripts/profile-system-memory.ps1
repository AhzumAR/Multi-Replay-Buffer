[CmdletBinding()]
param(
    [int] $DurationSeconds = 60,

    [int] $IntervalSeconds = 5,

    [string] $Label = 'system-memory-profile',

    [string] $OutputDirectory = 'release/profiles',

    [int] $TopProcessCount = 10
)

$ErrorActionPreference = 'Stop'

if ($DurationSeconds -lt 2) {
    throw 'DurationSeconds must be at least 2.'
}

if ($IntervalSeconds -lt 1) {
    throw 'IntervalSeconds must be at least 1.'
}

if ($TopProcessCount -lt 1) {
    throw 'TopProcessCount must be at least 1.'
}

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$OutputRoot = Join-Path $ProjectRoot $OutputDirectory
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$Timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$SafeLabel = $Label -replace '[^A-Za-z0-9_.-]', '-'
$CsvPath = Join-Path $OutputRoot "$Timestamp-$SafeLabel.csv"
$SummaryPath = Join-Path $OutputRoot "$Timestamp-$SafeLabel.summary.json"

$Samples = New-Object System.Collections.Generic.List[object]
$EndTime = (Get-Date).AddSeconds($DurationSeconds)

while ((Get-Date) -lt $EndTime) {
    Start-Sleep -Seconds $IntervalSeconds

    $Now = Get-Date
    $Memory = Get-CimInstance Win32_OperatingSystem
    $TotalRAMGB = [Math]::Round($Memory.TotalVisibleMemorySize / 1MB, 3)
    $FreeRAMGB = [Math]::Round($Memory.FreePhysicalMemory / 1MB, 3)
    $UsedRAMPercent = [Math]::Round((1 - ($Memory.FreePhysicalMemory / $Memory.TotalVisibleMemorySize)) * 100, 3)

    $TopProcesses = Get-Process |
        Sort-Object WorkingSet64 -Descending |
        Select-Object -First $TopProcessCount |
        ForEach-Object {
            '{0}({1}) ws={2}MB private={3}MB' -f $_.ProcessName, $_.Id, [Math]::Round($_.WorkingSet64 / 1MB, 1), [Math]::Round($_.PrivateMemorySize64 / 1MB, 1)
        }

    $ObsProcess = Get-Process obs64 -ErrorAction SilentlyContinue | Select-Object -First 1

    $Sample = [PSCustomObject]@{
        Timestamp = $Now.ToString('o')
        Label = $Label
        TotalRAMGB = $TotalRAMGB
        FreeRAMGB = $FreeRAMGB
        UsedRAMPercent = $UsedRAMPercent
        ObsProcessId = if ($ObsProcess) { $ObsProcess.Id } else { $null }
        ObsWorkingSetMB = if ($ObsProcess) { [Math]::Round($ObsProcess.WorkingSet64 / 1MB, 3) } else { $null }
        ObsPrivateMemoryMB = if ($ObsProcess) { [Math]::Round($ObsProcess.PrivateMemorySize64 / 1MB, 3) } else { $null }
        TopProcesses = $TopProcesses -join '; '
    }

    $Samples.Add($Sample)
}

$Samples | Export-Csv -Path $CsvPath -NoTypeInformation

$MaxRamSample = $Samples | Sort-Object UsedRAMPercent -Descending | Select-Object -First 1
$Summary = [PSCustomObject]@{
    Label = $Label
    DurationSeconds = $DurationSeconds
    IntervalSeconds = $IntervalSeconds
    SampleCount = $Samples.Count
    AverageUsedRAMPercent = [Math]::Round(($Samples | Measure-Object UsedRAMPercent -Average).Average, 3)
    MaxUsedRAMPercent = [Math]::Round(($Samples | Measure-Object UsedRAMPercent -Maximum).Maximum, 3)
    MinFreeRAMGB = [Math]::Round(($Samples | Measure-Object FreeRAMGB -Minimum).Minimum, 3)
    MaxObsWorkingSetMB = [Math]::Round(($Samples | Where-Object { $_.ObsWorkingSetMB -ne $null } | Measure-Object ObsWorkingSetMB -Maximum).Maximum, 3)
    MaxObsPrivateMemoryMB = [Math]::Round(($Samples | Where-Object { $_.ObsPrivateMemoryMB -ne $null } | Measure-Object ObsPrivateMemoryMB -Maximum).Maximum, 3)
    MaxRamTimestamp = if ($MaxRamSample) { $MaxRamSample.Timestamp } else { $null }
    TopProcessesAtMaxRam = if ($MaxRamSample) { $MaxRamSample.TopProcesses } else { $null }
    CsvPath = $CsvPath
}

$Summary | ConvertTo-Json | Set-Content -Path $SummaryPath -Encoding UTF8
$Summary
