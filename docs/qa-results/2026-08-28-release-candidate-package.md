# Release Candidate Package - 2026-08-28

This pass rebuilt and validated the Windows x64 release-candidate package after adding the dockable UI.

Build inputs:

- Version: 0.1.0
- Configuration: RelWithDebInfo
- Target: Windows x64
- OBS Studio SDK dependency: 31.1.1
- Tested runtime support scope for this release candidate: OBS Studio 32.x on Windows x64
- Local runtime tested: OBS Studio 32.2.1

Package artifact:

- Path: `release/multi-replay-buffer-0.1.0-windows-x64.zip`
- Size: 643913 bytes
- SHA-256: `BA4C28E97B10D7310D2B837C40AEE2B3B88081E8D7A90732DF52B54BF4FDD362`

Commands:

```powershell
.\scripts\package-windows.ps1
.\scripts\check-package-windows.ps1
```

## Result

| Check | Result |
| --- | --- |
| Package created | OK |
| `multi-replay-buffer/bin/64bit/multi-replay-buffer.dll` present | OK |
| `multi-replay-buffer/bin/64bit/multi-replay-buffer.pdb` present | OK |
| `multi-replay-buffer/data/locale/en-US.ini` present | OK |
| Package checker status | OK |

## Support Statement

This package is a Windows x64 OBS 32.x release candidate with the dockable Multi Replay Buffer UI. OBS Studio 32.2.1 has passed local smoke, stress, resource, package, replay-file, and dock UI validation. OBS 31.x and other OBS versions are not certified until tested.
