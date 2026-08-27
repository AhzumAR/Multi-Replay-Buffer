# Multi Replay Buffer

Multi Replay Buffer is a native OBS Studio plugin that saves multiple replay lengths from one encoded replay buffer flow.

The plugin follows OBS's normal Replay Buffer lifecycle: start the standard OBS Replay Buffer, then use the Multi Replay Buffer tools or hotkeys to save one configured slot or all enabled slots.

## Current Status

This project is still in development. It is useful for local testing, but it is not release-ready yet.

Known working local setup:

| Item | Version |
| --- | --- |
| OBS Studio used for runtime smoke tests | 32.2.1 |
| OBS Studio SDK used for builds | 31.1.1 |
| Windows build target | x64 |

Expected support target for the first release is OBS Studio 31.x and 32.x on Windows x64. Do not assume older or newer OBS versions are supported until they are tested.

## Features

- Starts and stops with OBS's normal Replay Buffer.
- Stores encoded packets without re-encoding saved clips.
- Supports multiple OBS audio tracks.
- Saves individual replay slots or all enabled slots.
- Provides OBS hotkeys for each save action.
- Provides `Tools -> Multi Replay Buffer Settings` for enabling slots and editing slot durations.

## Windows Install From Zip

1. Download or build `multi-replay-buffer-0.1.0-windows-x64.zip`.
2. Close OBS Studio.
3. Extract the zip into:

   ```text
   C:\ProgramData\obs-studio\plugins
   ```

4. Confirm this file exists after extraction:

   ```text
   C:\ProgramData\obs-studio\plugins\multi-replay-buffer\bin\64bit\multi-replay-buffer.dll
   ```

5. Start OBS Studio.
6. Open `Tools -> Multi Replay Buffer Settings`.

## Local Build

Configure and build:

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64
```

Install into the local OBS plugin folder:

```powershell
cmake --install build_x64 --config RelWithDebInfo --prefix C:/ProgramData/obs-studio/plugins
```

Create a local installable zip:

```powershell
.\scripts\package-windows.ps1
```

The zip is written to `release\multi-replay-buffer-0.1.0-windows-x64.zip`.

## Release Gates

Before calling this plugin release-ready:

- Package artifacts must install cleanly on a fresh OBS setup.
- OBS 31.x and 32.x compatibility must be tested explicitly.
- Start, stop, save, and settings changes must survive repeated use without crashes or hangs.
- Resource use must be profiled against normal OBS Replay Buffer. The goal is no extra encoding and minimal CPU/GPU overhead, with predictable extra RAM for the stored encoded packets.
- Saved files must preserve the selected OBS video encoder and enabled audio tracks.

The detailed release QA checklist is in `docs\qa-checklist.md`.
