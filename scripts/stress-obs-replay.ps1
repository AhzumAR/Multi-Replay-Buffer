[CmdletBinding()]
param(
    [int] $Cycles = 3,

    [int] $WarmupSeconds = 10,

    [int] $SaveWaitSeconds = 5,

    [int] $CooldownSeconds = 3,

    [string] $OutputDirectory = 'release/stress',

    [string] $ObsExe = 'C:\Program Files\obs-studio\bin\64bit\obs64.exe',

    [int] $MaxLogLines = 80,

    [string[]] $ExpectedSavedSlots = @(),

    [string[]] $ForbiddenSavedSlots = @(),

    [switch] $ExpectAllSlotsDisabledWarning,

    [switch] $CloseObsWhenDone
)

$ErrorActionPreference = 'Stop'

if ($Cycles -lt 1) {
    throw 'Cycles must be at least 1.'
}

if ($MaxLogLines -lt 1) {
    throw 'MaxLogLines must be at least 1.'
}

if (!(Test-Path -LiteralPath $ObsExe)) {
    throw "OBS executable not found: $ObsExe"
}

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$OutputRoot = Join-Path $ProjectRoot $OutputDirectory
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Windows.Forms

Add-Type @'
using System;
using System.Runtime.InteropServices;

public static class NativeWindowMethods
{
    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);
}
'@

function Get-ObsMainProcess {
    Get-Process obs64 -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -and $_.MainWindowTitle -ne 'OBS is already running' } |
        Sort-Object @{ Expression = { if ($_.MainWindowTitle -like 'OBS *') { 0 } else { 1 } } }, StartTime |
        Select-Object -First 1
}

function Close-AlreadyRunningPrompts {
    Get-Process obs64 -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -eq 'OBS is already running' } |
        ForEach-Object { $_.CloseMainWindow() | Out-Null }
}

function Get-ObsWindow {
    param([Parameter(Mandatory)] [int] $ProcessId)

    $Root = [Windows.Automation.AutomationElement]::RootElement
    $Condition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::ProcessIdProperty,
        $ProcessId
    )

    $Root.FindFirst([Windows.Automation.TreeScope]::Children, $Condition)
}

function Set-ObsForeground {
    param([Parameter(Mandatory)] [System.Diagnostics.Process] $Process)

    if ($Process.MainWindowHandle -ne 0) {
        [NativeWindowMethods]::SetForegroundWindow($Process.MainWindowHandle) | Out-Null
        Start-Sleep -Milliseconds 250
    }
}

function Dismiss-OpenMenus {
    try {
        [System.Windows.Forms.SendKeys]::SendWait('{ESC}')
        Start-Sleep -Milliseconds 150
    } catch {
    }
}

function Find-ElementByName {
    param(
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $RootElement,
        [Parameter(Mandatory)] [Windows.Automation.TreeScope] $Scope,
        [Parameter(Mandatory)] [string] $Name,
        [int] $TimeoutMilliseconds = 3000
    )

    $Condition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::NameProperty,
        $Name
    )
    $Deadline = (Get-Date).AddMilliseconds($TimeoutMilliseconds)

    do {
        $Element = $RootElement.FindFirst($Scope, $Condition)
        if ($Element) {
            return $Element
        }

        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $Deadline)

    return $null
}

function Wait-ObsMainProcess {
    param([int] $TimeoutSeconds = 30)

    $Deadline = (Get-Date).AddSeconds($TimeoutSeconds)

    do {
        Close-AlreadyRunningPrompts

        $Process = Get-ObsMainProcess
        if ($Process) {
            return $Process
        }

        Start-Sleep -Milliseconds 500
    } while ((Get-Date) -lt $Deadline)

    throw 'Timed out waiting for OBS main window.'
}

function Invoke-Button {
    param(
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $Window,
        [Parameter(Mandatory)] [string] $Name
    )

    Dismiss-OpenMenus
    $Button = Find-ElementByName -RootElement $Window -Scope ([Windows.Automation.TreeScope]::Descendants) -Name $Name

    if (!$Button) {
        throw "Button not found: $Name"
    }

    $Button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Stop-ReplayBufferIfActive {
    param([Parameter(Mandatory)] [int] $ProcessId)

    $Process = Get-Process -Id $ProcessId -ErrorAction SilentlyContinue
    if (!$Process) {
        return
    }

    Set-ObsForeground -Process $Process

    $Window = Get-ObsWindow -ProcessId $ProcessId
    if (!$Window) {
        return
    }

    $StopButton = Find-ElementByName -RootElement $Window -Scope ([Windows.Automation.TreeScope]::Descendants) -Name 'Stop Replay Buffer' -TimeoutMilliseconds 1000
    if ($StopButton) {
        $StopButton.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Start-Sleep -Seconds $CooldownSeconds
    }
}

function Invoke-ToolsMenuItem {
    param(
        [Parameter(Mandatory)] [System.Diagnostics.Process] $Process,
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $Window,
        [Parameter(Mandatory)] [string] $Name
    )

    $Root = [Windows.Automation.AutomationElement]::RootElement

    for ($Attempt = 1; $Attempt -le 5; $Attempt++) {
        Set-ObsForeground -Process $Process

        Dismiss-OpenMenus

        $Window = Get-ObsWindow -ProcessId $Process.Id
        if (!$Window) {
            throw 'OBS main window UI was not found.'
        }

        $Tools = Find-ElementByName -RootElement $Window -Scope ([Windows.Automation.TreeScope]::Descendants) -Name 'Tools'
        if (!$Tools) {
            Start-Sleep -Milliseconds 500
            continue
        }

        try {
            $Tools.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
        } catch {
            $Tools.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        }

        $Item = Find-ElementByName -RootElement $Root -Scope ([Windows.Automation.TreeScope]::Descendants) -Name $Name -TimeoutMilliseconds 2500
        if ($Item) {
            $Item.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
            return
        }

        Start-Sleep -Milliseconds 500
    }

    throw "Tools menu item not found: $Name"
}

function Show-MultiReplayDock {
    param(
        [Parameter(Mandatory)] [System.Diagnostics.Process] $Process,
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $Window
    )

    $Dock = Find-ElementByName -RootElement $Window -Scope ([Windows.Automation.TreeScope]::Descendants) -Name 'Multi Replay Buffer' -TimeoutMilliseconds 1000
    if ($Dock) {
        return
    }

    Invoke-ToolsMenuItem -Process $Process -Window $Window -Name 'Multi Replay Buffer'
    Start-Sleep -Milliseconds 750
}

function Invoke-DockSaveAll {
    param(
        [Parameter(Mandatory)] [System.Diagnostics.Process] $Process,
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $Window
    )

    Show-MultiReplayDock -Process $Process -Window $Window
    Dismiss-OpenMenus

    $Window = Get-ObsWindow -ProcessId $Process.Id
    if (!$Window) {
        throw 'OBS main window UI was not found.'
    }

    $SaveAll = Find-ElementByName -RootElement $Window -Scope ([Windows.Automation.TreeScope]::Descendants) -Name 'Save All' -TimeoutMilliseconds 3000
    if (!$SaveAll) {
        throw 'Multi Replay Buffer dock Save All button not found.'
    }

    $SaveAll.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Try-DismissSafeModePrompt {
    $Root = [Windows.Automation.AutomationElement]::RootElement
    $Condition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::NameProperty,
        'Run in Normal Mode'
    )
    $Button = $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $Condition)

    if ($Button) {
        $Button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
        Start-Sleep -Seconds 5
    }
}

function Get-LatestObsLog {
    Get-ChildItem "$env:APPDATA\obs-studio\logs" -Filter '*.txt' |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
}

function Read-LogFromPosition {
    param(
        [Parameter(Mandatory)] [string] $Path,
        [long] $Position = 0
    )

    $Stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read,
        [System.IO.FileShare]::ReadWrite)
    $Reader = $null

    try {
        [void]$Stream.Seek($Position, [System.IO.SeekOrigin]::Begin)
        $Reader = New-Object System.IO.StreamReader($Stream)
        return $Reader.ReadToEnd()
    } finally {
        if ($Reader) {
            $Reader.Dispose()
        } else {
            $Stream.Dispose()
        }
    }
}

$StartedObs = $false
Close-AlreadyRunningPrompts
$Process = Get-ObsMainProcess
if (!$Process) {
    Start-Process -FilePath $ObsExe -WorkingDirectory (Split-Path -Path $ObsExe)
    $StartedObs = $true
}

Start-Sleep -Seconds 7
Try-DismissSafeModePrompt

$Process = Wait-ObsMainProcess
$Window = Get-ObsWindow -ProcessId $Process.Id
if (!$Window) {
    throw 'OBS main window UI was not found.'
}
Show-MultiReplayDock -Process $Process -Window $Window

$Log = Get-LatestObsLog
$LogStartPosition = 0
if ($Log -and (Test-Path -LiteralPath $Log.FullName)) {
    $LogStartPosition = (Get-Item -LiteralPath $Log.FullName).Length
}
Stop-ReplayBufferIfActive -ProcessId $Process.Id
$StartedAt = Get-Date
$CycleResults = New-Object System.Collections.Generic.List[object]

for ($Cycle = 1; $Cycle -le $Cycles; $Cycle++) {
    $CycleStart = Get-Date
    $CycleStatus = 'OK'
    $ErrorText = ''
    $StartedThisCycle = $false

    try {
        $Window = Get-ObsWindow -ProcessId $Process.Id
        Set-ObsForeground -Process $Process
        Invoke-Button -Window $Window -Name 'Start Replay Buffer'
        $StartedThisCycle = $true
        Start-Sleep -Seconds $WarmupSeconds

        $Window = Get-ObsWindow -ProcessId $Process.Id
        Invoke-DockSaveAll -Process $Process -Window $Window
        Start-Sleep -Seconds $SaveWaitSeconds

        $Window = Get-ObsWindow -ProcessId $Process.Id
        Set-ObsForeground -Process $Process
        Invoke-Button -Window $Window -Name 'Stop Replay Buffer'
        $StartedThisCycle = $false
        Start-Sleep -Seconds $CooldownSeconds
    } catch {
        $CycleStatus = 'Failed'
        $ErrorText = $_.Exception.Message

        if ($StartedThisCycle) {
            Stop-ReplayBufferIfActive -ProcessId $Process.Id
        }
    }

    $CurrentProcess = Get-Process -Id $Process.Id -ErrorAction SilentlyContinue
    if (!$CurrentProcess) {
        $CycleStatus = 'Failed'
        if (!$ErrorText) {
            $ErrorText = 'OBS process exited unexpectedly.'
        }
    }

    $CycleResults.Add([PSCustomObject]@{
        Cycle = $Cycle
        Status = $CycleStatus
        Error = $ErrorText
        StartedAt = $CycleStart.ToString('o')
        FinishedAt = (Get-Date).ToString('o')
    })

    if ($CycleStatus -ne 'OK') {
        break
    }
}

$LogLines = @()
if ($Log -and (Test-Path -LiteralPath $Log.FullName)) {
    $Needles = @(
        'requesting OBS replay save',
        'OBS replay saved',
        'background trim started',
        'saved replay slot',
        'failed to save replay slot',
        'cannot save'
    )

    $LogContent = Read-LogFromPosition -Path $Log.FullName -Position $LogStartPosition
    $LogLines = $LogContent -split "\r?\n" | Where-Object {
        $Line = $_
        $Needles | Where-Object { $Line.Contains($_) } | Select-Object -First 1
    }

    if (@($LogLines).Count -gt $MaxLogLines) {
        $LogLines = $LogLines | Select-Object -Last $MaxLogLines
    }
}

if ($StartedObs -and $CloseObsWhenDone) {
    $Process = Get-Process -Id $Process.Id -ErrorAction SilentlyContinue
    if ($Process) {
        $Process.CloseMainWindow() | Out-Null
    }
}

$Timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$ResultPath = Join-Path $OutputRoot "$Timestamp-stress-result.json"
$PassedCycles = @($CycleResults | Where-Object { $_.Status -eq 'OK' }).Count
$FailedCycles = @($CycleResults | Where-Object { $_.Status -ne 'OK' }).Count
$ValidationErrors = New-Object System.Collections.Generic.List[string]

foreach ($Slot in $ExpectedSavedSlots) {
    $Saved = @($LogLines | Where-Object { $_ -like "*saved replay slot '$Slot'*" }).Count
    if ($Saved -lt 1) {
        $ValidationErrors.Add("Expected at least one saved replay for $Slot.")
    }
}

foreach ($Slot in $ForbiddenSavedSlots) {
    $Queued = @($LogLines | Where-Object { $_ -like "*background trim started for replay slot '$Slot'*" }).Count
    $Saved = @($LogLines | Where-Object { $_ -like "*saved replay slot '$Slot'*" }).Count

    if ($Queued -gt 0 -or $Saved -gt 0) {
        $ValidationErrors.Add("Expected no trim/save activity for $Slot, but found $Queued trim and $Saved save lines.")
    }
}

if ($ExpectAllSlotsDisabledWarning) {
    $WarningCount = @($LogLines | Where-Object { $_ -like '*cannot save all replay slots because every slot is disabled*' }).Count
    if ($WarningCount -lt 1) {
        $ValidationErrors.Add("Expected all-slots-disabled warning.")
    }
}

$RunFailed = $FailedCycles -ne 0 -or $ValidationErrors.Count -ne 0

$Summary = [PSCustomObject]@{
    StartedAt = $StartedAt.ToString('o')
    FinishedAt = (Get-Date).ToString('o')
    CyclesRequested = $Cycles
    CyclesCompleted = $PassedCycles
    Status = if (!$RunFailed) { 'OK' } else { 'Failed' }
    ObsProcessId = $Process.Id
    ObsLog = if ($Log) { $Log.FullName } else { '' }
    CycleResults = $CycleResults
    ValidationErrors = $ValidationErrors
    MatchingLogLines = $LogLines
}

$Json = $Summary | ConvertTo-Json -Depth 5
$Json | Set-Content -Path $ResultPath -Encoding UTF8

[PSCustomObject]@{
    StartedAt = $Summary.StartedAt
    FinishedAt = $Summary.FinishedAt
    CyclesRequested = $Summary.CyclesRequested
    CyclesCompleted = $Summary.CyclesCompleted
    Status = $Summary.Status
    ObsProcessId = $Summary.ObsProcessId
    ObsLog = $Summary.ObsLog
    ResultPath = $ResultPath
    ValidationErrorCount = $ValidationErrors.Count
    MatchingLogLineCount = @($LogLines).Count
} | ConvertTo-Json -Depth 3

if ($Summary.Status -ne 'OK') {
    exit 1
}
