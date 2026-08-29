# 2026-08-29 Low-Memory Replay Save Validation

This pass investigated high OBS memory use during a real stream test and validated a lower-memory save design.

## Verdict

The previous plugin design duplicated replay-buffer packet retention inside `obs64.exe`. With OBS Replay Buffer already holding the normal replay window, the plugin's second rolling packet buffer added substantial RAM use during longer real-stream tests.

Measured during the August 28, 2026 stream test:

| Scenario | OBS working set |
| --- | ---: |
| Plugin enabled, duplicate packet buffer design | 30.99 GB max |
| Plugin disabled, same OBS 25 min / 15 GB replay setting | 17.17 GB max |

The delta was roughly 12-14 GB in this local setup, which is too high for the release goal.

## Fix Validated

The plugin no longer starts a second in-memory replay output when OBS Replay Buffer starts. Save actions now:

1. Request OBS's normal Replay Buffer save.
2. Wait for `OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED`.
3. Read the saved replay path from `obs_frontend_get_last_replay()`.
4. Use bundled FFmpeg to stream-copy slot-length files from the saved replay.

This shifts extra work to save time and avoids retaining a duplicate rolling replay buffer while streaming.

## Local Validation

Commands:

```powershell
cmake --build --preset windows-x64 --config RelWithDebInfo
.\scripts\stress-obs-replay.ps1 -Cycles 1 -WarmupSeconds 90 -SaveWaitSeconds 40 -CooldownSeconds 5
.\scripts\check-replay-files.ps1 -StressResultPath .\release\stress\20260829-184511-stress-result.json -MinDurationSeconds 15 -MinAudioStreams 1
.\scripts\stress-obs-replay.ps1 -Cycles 1 -WarmupSeconds 25 -SaveWaitSeconds 20 -CooldownSeconds 5 -ExpectedSavedSlots @('Slot 1','Slot 2','Slot 3') -CloseObsWhenDone
.\scripts\check-replay-files.ps1 -StressResultPath .\release\stress\20260829-185728-stress-result.json -MinDurationSeconds 15 -MinAudioStreams 1
.\scripts\package-windows.ps1
.\scripts\check-package-windows.ps1
```

Results:

| Gate | Result |
| --- | --- |
| Build | Passed |
| Dock Save All smoke | Passed |
| Replay file validation | 3 checked, 3 passed |
| Installed plugin with bundled FFmpeg/DLLs | Passed |
| Duplicate save guard smoke | Passed |
| Windows package validation | Passed |

During the 90-second memory smoke with the fixed plugin enabled, OBS stayed around 0.55 GB working set in the local non-streaming smoke window instead of jumping to the previous 30 GB range. A full real-stream profile should still be repeated before publishing.

## Package

`release\multi-replay-buffer-0.1.0-windows-x64.zip`

- Size: 22,027,172 bytes
- SHA-256: `C290E5985FBC3A6B444AE2495E608A499B461E7EA3A20BF8CEF3DCB9F49BB112`
- Includes `multi-replay-buffer/data/bin/ffmpeg.exe` and required FFmpeg DLLs from the OBS dependency bundle.
