# Local Dock UI Smoke Test - 2026-08-28

This pass checks the dockable OBS UI added for Multi Replay Buffer.

Test machine state:

- OBS Studio runtime: 32.2.1
- Profile: Untitled
- Scene collection: Multistream Aitum
- Build configuration: RelWithDebInfo
- Installed plugin path: `C:\ProgramData\obs-studio\plugins\multi-replay-buffer`

## Result

| Check | Status |
| --- | --- |
| Plugin loaded successfully | OK |
| Multi Replay Buffer dock registered | OK |
| Tools menu reduced to a single `Multi Replay Buffer` shortcut | OK |
| Old plugin Tools entries removed from the menu | OK |
| Dock displayed OBS Replay Buffer status | OK |
| Dock displayed Multi Replay Buffer status | OK |
| Dock displayed Slot 1, Slot 2, and Slot 3 controls | OK |
| Save All disabled while OBS Replay Buffer was stopped | OK |
| Dock-based Save All flow saved Slot 1, Slot 2, and Slot 3 | OK |
| 3-cycle dock-based Save All stress pass | OK |

Verification command:

```powershell
.\scripts\stress-obs-replay.ps1 -Cycles 1 -WarmupSeconds 5 -SaveWaitSeconds 4 -CooldownSeconds 2 -MaxLogLines 80 -ExpectedSavedSlots @('Slot 1','Slot 2','Slot 3')
```

Stress result:

- `release/stress/20260828-114700-stress-result.json`
- Cycles requested: 1
- Cycles completed: 1
- Status: OK
- Validation errors: 0

Follow-up dock stress result:

- `release/stress/20260828-114900-stress-result.json`
- Cycles requested: 3
- Cycles completed: 3
- Status: OK
- Validation errors: 0

## Interpretation

The dock is now the primary user-facing control surface. The OBS Tools menu is no longer filled with separate Multi Replay Buffer settings, save, test, and packet logger entries; it only contains one shortcut for showing the dock.
