# Local Stability Stress Test - 2026-08-27

This is a short local smoke/stress pass for the Windows OBS UI flow. It is not a full release certification run.

Test machine state:

- OBS Studio runtime: 32.2.1
- Profile: Untitled
- Scene collection: Multistream Aitum
- Stress script: `scripts/stress-obs-replay.ps1`
- Cycles: 3
- Warmup per cycle: 8 seconds
- Save wait per cycle: 6 seconds
- Cooldown per cycle: 3 seconds

Multi Replay Buffer slot state during the run:

- Slot 1: enabled, 120 seconds
- Slot 2: enabled, 300 seconds
- Slot 3: enabled, 900 seconds

## Result

| Result file | Cycles requested | Cycles completed | Status |
| --- | ---: | ---: | --- |
| `release/stress/20260827-123753-stress-result.json` | 3 | 3 | OK |

Observed behavior:

- OBS stayed running and responsive through all cycles.
- The normal OBS `Start Replay Buffer` and `Stop Replay Buffer` controls worked each cycle.
- `Tools -> Multi Replay Buffer Save All` queued and saved all three enabled slots each cycle.
- No `failed to save replay slot` or `cannot save` messages were observed in the matching plugin log lines.

Representative OBS log lines:

```text
[multi-replay-buffer] multi replay output started
[multi-replay-buffer] queueing replay slot 'Slot 1'
[multi-replay-buffer] queueing replay slot 'Slot 2'
[multi-replay-buffer] queueing replay slot 'Slot 3'
[multi-replay-buffer] saved replay slot 'Slot 1'
[multi-replay-buffer] saved replay slot 'Slot 2'
[multi-replay-buffer] saved replay slot 'Slot 3'
[multi-replay-buffer] multi replay output stopped
```

## Interpretation

This pass confirms the basic repeated start/save-all/stop loop works on the local OBS 32.2.1 install with three enabled replay slots. Before release, this still needs the full 10-cycle manual checklist, disabled-slot checks, settings persistence checks, playable-file inspection, and the OBS 31.x/32.x compatibility matrix.
