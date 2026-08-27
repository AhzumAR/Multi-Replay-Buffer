# Local Resource Profile - 2026-08-27

This is an initial short profiling pass, not a release certification run.

Test machine state:

- OBS Studio runtime: 32.2.1
- Profile: Untitled
- Scene collection: Multistream Aitum
- Sample duration: 30 seconds per run
- Sampling interval: 1 second
- Metric source: Windows `obs64` process CPU and memory counters

Multi Replay Buffer slot state during comparison run:

- Slot 1: enabled, 120 seconds
- Slot 2: enabled, 300 seconds
- Slot 3: enabled, 900 seconds

## Results

| Run | Avg CPU | Max CPU | Avg Working Set | Max Working Set | Avg Private Memory | Max Private Memory |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Normal OBS Replay Buffer | 1.449% | 1.799% | 563.819 MB | 566.301 MB | 909.332 MB | 911.930 MB |
| Multi Replay Buffer installed/running | 1.129% | 1.991% | 564.367 MB | 572.816 MB | 917.463 MB | 925.434 MB |

Observed delta for this short run:

- Average CPU: -0.320 percentage points
- Max CPU: +0.192 percentage points
- Average working set: +0.548 MB
- Max working set: +6.515 MB
- Average private memory: +8.131 MB
- Max private memory: +13.504 MB

OBS log summary from the Multi Replay Buffer run:

```text
[multi-replay-buffer] multi replay output started
[multi-replay-buffer] multi replay output stopped: video=2307
[multi-replay-buffer] multi replay output stopped: audio_tracks=[1801,1801,1801,1801,1801,0]
[multi-replay-buffer] multi replay output stopped: master_buffer_packets=11312 bytes=10497887 span=38.43 sec trimmed=0
```

## Interpretation

This short run did not show meaningful extra CPU while buffering. Memory was slightly higher with Multi Replay Buffer, which is expected because the plugin stores encoded packets for its configured replay slots.

This does not replace the release gate. A real release profile still needs longer runs with stable test scenes, a fixed slot configuration, save events during sampling, and the full supported OBS version matrix.

