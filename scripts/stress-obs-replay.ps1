[CmdletBinding()]
param(
    [int] $Cycles = 3,

    [int] $WarmupSeconds = 10,

    [int] $SaveWaitSeconds = 5,

    [int] $CooldownSeconds = 3,

    [string] $OutputDirectory = 'release/stress',

    [string] $ObsExe = 'C:\Program Files\obs-studio\bin\64bit\obs64.exe',

    [int] $MaxLogLines = 80,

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

function Get-ObsMainProcess {
    Get-Process obs64 -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 -and $_.MainWindowTitle -like 'OBS *' -and $_.MainWindowTitle -ne 'OBS is already running' } |
        Select-Object -First 1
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

function Wait-ObsMainProcess {
    param([int] $TimeoutSeconds = 30)

    $Deadline = (Get-Date).AddSeconds($TimeoutSeconds)

    do {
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

    $Condition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::NameProperty,
        $Name
    )
    $Button = $Window.FindFirst([Windows.Automation.TreeScope]::Descendants, $Condition)

    if (!$Button) {
        throw "Button not found: $Name"
    }

    $Button.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
}

function Invoke-ToolsMenuItem {
    param(
        [Parameter(Mandatory)] [Windows.Automation.AutomationElement] $Window,
        [Parameter(Mandatory)] [string] $Name
    )

    $Root = [Windows.Automation.AutomationElement]::RootElement
    $ToolsCondition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::NameProperty,
        'Tools'
    )
    $Tools = $Window.FindFirst([Windows.Automation.TreeScope]::Descendants, $ToolsCondition)

    if (!$Tools) {
        throw 'Tools menu not found.'
    }

    try {
        $Tools.GetCurrentPattern([Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    } catch {
        $Tools.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    }

    Start-Sleep -Milliseconds 500

    $ItemCondition = New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::NameProperty,
        $Name
    )
    $Item = $Root.FindFirst([Windows.Automation.TreeScope]::Descendants, $ItemCondition)

    if (!$Item) {
        throw "Tools menu item not found: $Name"
    }

    $Item.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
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

$StartedObs = $false
if (!(Get-ObsMainProcess)) {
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

$Log = Get-LatestObsLog
$StartedAt = Get-Date
$CycleResults = New-Object System.Collections.Generic.List[object]

for ($Cycle = 1; $Cycle -le $Cycles; $Cycle++) {
    $CycleStart = Get-Date
    $CycleStatus = 'OK'
    $ErrorText = ''

    try {
        $Window = Get-ObsWindow -ProcessId $Process.Id
        Invoke-Button -Window $Window -Name 'Start Replay Buffer'
        Start-Sleep -Seconds $WarmupSeconds

        $Window = Get-ObsWindow -ProcessId $Process.Id
        Invoke-ToolsMenuItem -Window $Window -Name 'Multi Replay Buffer Save All'
        Start-Sleep -Seconds $SaveWaitSeconds

        $Window = Get-ObsWindow -ProcessId $Process.Id
        Invoke-Button -Window $Window -Name 'Stop Replay Buffer'
        Start-Sleep -Seconds $CooldownSeconds
    } catch {
        $CycleStatus = 'Failed'
        $ErrorText = $_.Exception.Message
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
    $LogLines = Select-String -Path $Log.FullName -Pattern @(
        'multi replay output started',
        'multi replay output stopped',
        'queueing replay slot',
        'saved replay slot',
        'failed to save replay slot',
        'cannot save'
    ) | ForEach-Object { $_.Line }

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

$Summary = [PSCustomObject]@{
    StartedAt = $StartedAt.ToString('o')
    FinishedAt = (Get-Date).ToString('o')
    CyclesRequested = $Cycles
    CyclesCompleted = $PassedCycles
    Status = if ($FailedCycles -eq 0) { 'OK' } else { 'Failed' }
    ObsProcessId = $Process.Id
    ObsLog = if ($Log) { $Log.FullName } else { '' }
    CycleResults = $CycleResults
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
    MatchingLogLineCount = @($LogLines).Count
} | ConvertTo-Json -Depth 3

if ($Summary.Status -ne 'OK') {
    exit 1
}
