# Local Stability Stress Test - 2026-08-27

This is a short local smoke/stress pass for the Windows OBS UI flow. It is not a full release certification run.

Test machine state:

- OBS Studio runtime: 32.2.1
- Profile: Untitled
- Scene collection: Multistream Aitum
- Stress script: `scripts/stress-obs-replay.ps1`
- Main stress cycles: 10
- Main stress warmup per cycle: 8 seconds
- Main stress save wait per cycle: 6 seconds
- Main stress cooldown per cycle: 3 seconds

Multi Replay Buffer slot state during the run:

- Slot 1: enabled, 120 seconds
- Slot 2: enabled, 300 seconds
- Slot 3: enabled, 900 seconds

## Result

| Result file | Cycles requested | Cycles completed | Status |
| --- | ---: | ---: | --- |
| `release/stress/20260827-123753-stress-result.json` | 3 | 3 | OK |
| `release/stress/20260827-125221-stress-result.json` | 10 | 10 | OK |

Observed behavior:

- OBS stayed running and responsive through all cycles.
- The normal OBS `Start Replay Buffer` and `Stop Replay Buffer` controls worked each cycle.
- `Tools -> Multi Replay Buffer Save All` queued and saved all three enabled slots each cycle.
- No `failed to save replay slot` or `cannot save` messages were observed in the matching plugin log lines.

Additional slot-state checks:

| Result file | Scenario | Expected behavior | Status |
| --- | --- | --- | --- |
| `release/stress/20260827-125804-stress-result.json` | All slots enabled after fresh OBS launch | Slot 1, Slot 2, and Slot 3 save | OK |
| `release/stress/20260827-125851-stress-result.json` | Slot 2 disabled | Slot 1 and Slot 3 save; Slot 2 does not queue or save | OK |
| `release/stress/20260827-125936-stress-result.json` | Slot 1, Slot 2, and Slot 3 disabled | Save All refuses to save and logs the all-disabled warning | OK |
| `release/stress/20260827-130025-stress-result.json` | Original profile settings restored and OBS relaunched | Slot 1, Slot 2, and Slot 3 save | OK |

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

This pass confirms the repeated start/save-all/stop loop works on the local OBS 32.2.1 install with three enabled replay slots. It also confirms disabled slots are skipped, Save All refuses to write when every slot is disabled, and the restored slot settings are read correctly after OBS relaunch.

Before release, this still needs direct playable-file inspection, a settings-dialog persistence pass using the user-facing dialog, and the OBS 31.x/32.x compatibility matrix.
