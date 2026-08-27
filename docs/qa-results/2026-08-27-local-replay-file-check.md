# Local Replay File Check - 2026-08-27

This pass checks the media files written during the local 10-cycle stability stress test.

Test source:

- Stress result: `release/stress/20260827-125221-stress-result.json`
- File checker: `scripts/check-replay-files.ps1`
- Checker result: `release/replay-file-check/20260827-133622-replay-file-check.json`
- Tooling: `ffprobe` and `ffmpeg`

Command:

```powershell
.\scripts\check-replay-files.ps1 -StressResultPath .\release\stress\20260827-125221-stress-result.json -MinDurationSeconds 1 -MinAudioStreams 1 -Decode
```

## Result

| Files checked | Files passed | Files failed | Status |
| ---: | ---: | ---: | --- |
| 30 | 30 | 0 | OK |

Per-slot summary:

| Slot | Files | Duration range | Size range | Video | Audio |
| --- | ---: | ---: | ---: | --- | --- |
| Slot 1 | 10 | 10.20s - 22.64s | 1.53 MB - 3.36 MB | H.264, 1 stream | AAC, 5 streams |
| Slot 2 | 10 | 10.20s - 22.64s | 1.53 MB - 3.36 MB | H.264, 1 stream | AAC, 5 streams |
| Slot 3 | 10 | 10.20s - 22.64s | 1.53 MB - 3.36 MB | H.264, 1 stream | AAC, 5 streams |

## Interpretation

All replay files from the 10-cycle local stress window were present, non-empty, parseable by `ffprobe`, decodeable by `ffmpeg`, and contained video plus the expected OBS audio tracks. The short durations are expected because this QA run used short warmup intervals rather than waiting for the full configured 120/300/900 second slot lengths.

Before release, this should be paired with manual playback spot checks in a media player and the OBS 31.x/32.x compatibility matrix.
