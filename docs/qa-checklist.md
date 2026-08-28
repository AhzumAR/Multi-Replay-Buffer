# Release QA Checklist

Use this checklist before tagging a release.

## Resource Profiling

Measure the same scene/profile twice:

1. Normal OBS Replay Buffer with the plugin not installed or temporarily removed.
2. OBS Replay Buffer with Multi Replay Buffer installed and the same slot configuration enabled.

For each run:

```powershell
.\scripts\profile-obs.ps1 -Label "normal-replay-buffer" -DurationSeconds 300
.\scripts\profile-obs.ps1 -Label "multi-replay-buffer" -DurationSeconds 300
```

Record average CPU, max CPU, average working set, max working set, average private memory, and max private memory.

Pass criteria:

- Multi Replay Buffer does not add another encoder session.
- CPU/GPU impact is minimal while buffering.
- RAM growth is predictable and bounded by the longest enabled slot duration, bitrate, and audio track count.
- Saving a slot causes only a short muxing spike.

## Stability Stress Test

Run on each supported OBS version:

1. Start OBS.
2. Start normal OBS Replay Buffer.
3. Wait 30 seconds.
4. Save Slot 1, Slot 2, Slot 3, and Save All.
5. Change slot durations in the Multi Replay Buffer dock.
6. Disable one slot and Save All.
7. Disable all slots and confirm Save All refuses to save.
8. Re-enable all slots.
9. Stop Replay Buffer.
10. Repeat the full cycle 10 times.

Pass criteria:

- OBS does not crash or hang.
- Every enabled slot saves a playable file.
- Disabled slots do not save.
- Settings persist after OBS restart.
- OBS logs show clean start/stop/save behavior.

The scripted local stress runner can cover the repeated start/save-all/stop flow:

```powershell
.\scripts\stress-obs-replay.ps1 -Cycles 10 -WarmupSeconds 8 -SaveWaitSeconds 6 -CooldownSeconds 3
```

Use the validation parameters for slot-state checks:

```powershell
.\scripts\stress-obs-replay.ps1 -Cycles 1 -ExpectedSavedSlots @('Slot 1','Slot 3') -ForbiddenSavedSlots @('Slot 2')
.\scripts\stress-obs-replay.ps1 -Cycles 1 -ForbiddenSavedSlots @('Slot 1','Slot 2','Slot 3') -ExpectAllSlotsDisabledWarning
```

Dock UI pass criteria:

- The Multi Replay Buffer dock registers in OBS.
- The Tools menu has only one plugin item: `Multi Replay Buffer`.
- The dock shows OBS Replay Buffer status and Multi Replay Buffer status.
- Slot controls show enabled state and duration for each slot.
- Save buttons are disabled while OBS Replay Buffer is stopped.
- Save buttons work while OBS Replay Buffer is running.

## Replay File Validation

Validate the files produced by a passing stress result:

```powershell
.\scripts\check-replay-files.ps1 -StressResultPath .\release\stress\<stress-result>.json -MinDurationSeconds 1 -MinAudioStreams 1 -Decode
```

Pass criteria:

- Every expected replay file exists and is non-empty.
- `ffprobe` can parse every file.
- Every file has a duration greater than the configured minimum.
- Every file has at least one video stream.
- Every file has the expected OBS audio streams.
- Every file decodes through `ffmpeg` without media errors.

## Compatibility Matrix

Minimum first-release target:

| Platform | OBS Version | Install | Load | Save Single | Save All | Settings | Result |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Windows x64 | 32.x | | | | | | |

Do not mark an OBS version supported until it has a completed row.

Future compatibility target:

| Platform | OBS Version | Install | Load | Save Single | Save All | Settings | Result |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Windows x64 | 31.x | Not tested | Not tested | Not tested | Not tested | Not tested | Not certified |

## Package Validation

Build and validate the Windows zip:

```powershell
.\scripts\package-windows.ps1
.\scripts\check-package-windows.ps1
```

Pass criteria:

- Zip contains `multi-replay-buffer/bin/64bit/multi-replay-buffer.dll`.
- Zip contains `multi-replay-buffer/data/locale/en-US.ini`.
- A fresh OBS install can load the extracted plugin.
