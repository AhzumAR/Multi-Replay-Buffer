[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $StressResultPath,

    [string] $OutputDirectory = 'release/replay-file-check',

    [string] $FfprobeExe = '',

    [string] $FfmpegExe = '',

    [int] $MinDurationSeconds = 1,

    [int] $MinAudioStreams = 1,

    [switch] $Decode,

    [switch] $IncludeAllLoggedFiles
)

$ErrorActionPreference = 'Stop'

if (!(Test-Path -LiteralPath $StressResultPath)) {
    throw "Stress result not found: $StressResultPath"
}

if (!$FfprobeExe) {
    $FfprobeCommand = Get-Command ffprobe -ErrorAction SilentlyContinue
    if (!$FfprobeCommand) {
        throw 'ffprobe was not found on PATH. Install FFmpeg or pass -FfprobeExe.'
    }

    $FfprobeExe = $FfprobeCommand.Source
}

if (!(Test-Path -LiteralPath $FfprobeExe)) {
    throw "ffprobe executable not found: $FfprobeExe"
}

if ($Decode -and !$FfmpegExe) {
    $FfmpegCommand = Get-Command ffmpeg -ErrorAction SilentlyContinue
    if (!$FfmpegCommand) {
        throw 'ffmpeg was not found on PATH. Install FFmpeg or pass -FfmpegExe.'
    }

    $FfmpegExe = $FfmpegCommand.Source
}

if ($Decode -and !(Test-Path -LiteralPath $FfmpegExe)) {
    throw "ffmpeg executable not found: $FfmpegExe"
}

if ($MinDurationSeconds -lt 0) {
    throw 'MinDurationSeconds must be 0 or greater.'
}

if ($MinAudioStreams -lt 0) {
    throw 'MinAudioStreams must be 0 or greater.'
}

$ProjectRoot = Resolve-Path -Path "$PSScriptRoot/.."
$OutputRoot = Join-Path $ProjectRoot $OutputDirectory
New-Item -ItemType Directory -Path $OutputRoot -Force | Out-Null

$StressResult = Get-Content -LiteralPath $StressResultPath -Raw | ConvertFrom-Json
$StartedAt = [datetime]$StressResult.StartedAt
$FinishedAt = [datetime]$StressResult.FinishedAt

$SavedFiles = New-Object System.Collections.Generic.List[object]

foreach ($Line in $StressResult.MatchingLogLines) {
    if ($Line -notmatch "saved replay slot '([^']+)' to '([^']+)'") {
        continue
    }

    $SlotName = $Matches[1]
    $Path = $Matches[2]
    $SavedAt = $null
    $SlotSeconds = $null

    if ($Path -match 'Replay (\d{4}-\d{2}-\d{2} \d{2}-\d{2}-\d{2}) Multi Replay Buffer (\d+)s') {
        $SavedAt = [datetime]::ParseExact($Matches[1], 'yyyy-MM-dd HH-mm-ss', $null)
        $SlotSeconds = [int]$Matches[2]
    }

    if (!$IncludeAllLoggedFiles -and $SavedAt) {
        if ($SavedAt -lt $StartedAt.AddSeconds(-2) -or $SavedAt -gt $FinishedAt.AddSeconds(2)) {
            continue
        }
    }

    $SavedFiles.Add([PSCustomObject]@{
        SlotName = $SlotName
        Path = $Path
        SavedAt = if ($SavedAt) { $SavedAt.ToString('o') } else { '' }
        SlotSeconds = $SlotSeconds
    })
}

$SavedFiles = $SavedFiles | Sort-Object SavedAt, SlotName, Path -Unique
$FileResults = New-Object System.Collections.Generic.List[object]
$Errors = New-Object System.Collections.Generic.List[string]

foreach ($SavedFile in $SavedFiles) {
    $Exists = Test-Path -LiteralPath $SavedFile.Path
    $SizeBytes = 0L
    $DurationSeconds = 0.0
    $VideoStreams = 0
    $AudioStreams = 0
    $VideoCodec = ''
    $AudioCodecs = @()
    $DecodeChecked = $false
    $DecodeError = ''
    $Status = 'OK'
    $ErrorText = ''

    if (!$Exists) {
        $Status = 'Failed'
        $ErrorText = 'File does not exist.'
    } else {
        $Item = Get-Item -LiteralPath $SavedFile.Path
        $SizeBytes = $Item.Length

        if ($SizeBytes -le 0) {
            $Status = 'Failed'
            $ErrorText = 'File is empty.'
        } else {
            $ProbeJson = & $FfprobeExe -v error -show_format -show_streams -of json $SavedFile.Path
            if ($LASTEXITCODE -ne 0) {
                $Status = 'Failed'
                $ErrorText = "ffprobe failed with exit code $LASTEXITCODE."
            } else {
                $Probe = $ProbeJson | ConvertFrom-Json
                $DurationSeconds = [double]$Probe.format.duration
                $Video = @($Probe.streams | Where-Object { $_.codec_type -eq 'video' })
                $Audio = @($Probe.streams | Where-Object { $_.codec_type -eq 'audio' })
                $VideoStreams = $Video.Count
                $AudioStreams = $Audio.Count
                $VideoCodec = if ($Video.Count -gt 0) { $Video[0].codec_name } else { '' }
                $AudioCodecs = @($Audio | ForEach-Object { $_.codec_name } | Sort-Object -Unique)

                if ($DurationSeconds -lt $MinDurationSeconds) {
                    $Status = 'Failed'
                    $ErrorText = "Duration is below $MinDurationSeconds second(s)."
                } elseif ($VideoStreams -lt 1) {
                    $Status = 'Failed'
                    $ErrorText = 'No video stream found.'
                } elseif ($AudioStreams -lt $MinAudioStreams) {
                    $Status = 'Failed'
                    $ErrorText = "Expected at least $MinAudioStreams audio stream(s)."
                }

                if ($Status -eq 'OK' -and $Decode) {
                    $DecodeChecked = $true
                    $DecodeOutput = & $FfmpegExe -v error -i $SavedFile.Path -map 0 -f null - 2>&1
                    if ($LASTEXITCODE -ne 0 -or @($DecodeOutput).Count -gt 0) {
                        $Status = 'Failed'
                        $DecodeError = ($DecodeOutput | Out-String).Trim()
                        if (!$DecodeError) {
                            $DecodeError = "ffmpeg decode failed with exit code $LASTEXITCODE."
                        }
                        $ErrorText = $DecodeError
                    }
                }
            }
        }
    }

    if ($Status -ne 'OK') {
        $Errors.Add("$($SavedFile.Path): $ErrorText")
    }

    $FileResults.Add([PSCustomObject]@{
        SlotName = $SavedFile.SlotName
        SlotSeconds = $SavedFile.SlotSeconds
        SavedAt = $SavedFile.SavedAt
        Path = $SavedFile.Path
        Exists = $Exists
        SizeBytes = $SizeBytes
        SizeMB = [math]::Round($SizeBytes / 1MB, 3)
        DurationSeconds = [math]::Round($DurationSeconds, 3)
        VideoStreams = $VideoStreams
        AudioStreams = $AudioStreams
        VideoCodec = $VideoCodec
        AudioCodecs = $AudioCodecs
        DecodeChecked = $DecodeChecked
        DecodeError = $DecodeError
        Status = $Status
        Error = $ErrorText
    })
}

$Timestamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$ResultPath = Join-Path $OutputRoot "$Timestamp-replay-file-check.json"
$PassedFiles = @($FileResults | Where-Object { $_.Status -eq 'OK' }).Count
$FailedFiles = @($FileResults | Where-Object { $_.Status -ne 'OK' }).Count

$Summary = [PSCustomObject]@{
    StressResultPath = (Resolve-Path -LiteralPath $StressResultPath).Path
    StartedAt = (Get-Date).ToString('o')
    FfprobeExe = $FfprobeExe
    FfmpegExe = $FfmpegExe
    Decode = [bool]$Decode
    IncludeAllLoggedFiles = [bool]$IncludeAllLoggedFiles
    MinDurationSeconds = $MinDurationSeconds
    MinAudioStreams = $MinAudioStreams
    FilesChecked = $FileResults.Count
    FilesPassed = $PassedFiles
    FilesFailed = $FailedFiles
    Status = if ($FailedFiles -eq 0 -and $FileResults.Count -gt 0) { 'OK' } else { 'Failed' }
    Errors = $Errors
    FileResults = $FileResults
}

$Json = $Summary | ConvertTo-Json -Depth 6
$Json | Set-Content -Path $ResultPath -Encoding UTF8

[PSCustomObject]@{
    StressResultPath = $Summary.StressResultPath
    FilesChecked = $Summary.FilesChecked
    FilesPassed = $Summary.FilesPassed
    FilesFailed = $Summary.FilesFailed
    Status = $Summary.Status
    ResultPath = $ResultPath
} | ConvertTo-Json -Depth 3

if ($Summary.Status -ne 'OK') {
    exit 1
}
