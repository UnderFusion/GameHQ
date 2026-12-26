# capture

Screenshots and the rolling replay buffer: Windows Graphics Capture, HDR tone
mapping, H.264 segment recording, WASAPI audio and MP4 export.

## Main classes
- `FramePumpService` / `FramePumpWorker` (`FramePumpPipeline.cpp`,
  `ReplaySaveCoordinator.cpp`) — GUI-side front end and the MTA worker that
  owns WGC, D3D11, the recorder and audio.
- `ScreenshotService`, `CapturePublisher`, `CaptureRequest` — encode pool,
  crash-safe `.part` publish journal, per-press request chain.
- `SegmentRecorder` — segment writers; joins `SegmentTimeline` (frame and audio
  timing), `SegmentRing` (footage files, `SegmentLease` export pins),
  `GpuFrameReader` (GPU scale and readback) and one of two video backends:
  `ReusedEncoderVideo` (one `HwH264Encoder`, BGRA → NV12 on the GPU) or
  `SinkWriterVideo` (a new encoder per segment).
- `ReplayBufferState`, `ReplayBufferOwners`, `ReplayEncodeLimits` — buffer
  state machine, owners and encoder size gate (GUI thread).
- `ReplayExportTask`, `ReplayExporter`, `Fmp4Index` — export thread,
  remux-concat, bounded fMP4 index.
- `AudioCapture`, `AudioSourcePolicy` — game or desktop loopback.
- `HdrCapabilities`, `hdr/` — HDR probe and tone mapping.

## Threading
WGC/D3D/MF/WASAPI calls run on the frame-pump worker (`QThread`, MTA). Extra
threads: segment-writer prep, game-audio drain, one replay export at a time,
and the 2-thread screenshot encode pool. Results reach the GUI thread through
queued signals. `HdrCapabilities::query` is run on `HdrStatusMonitor`'s pool.

## Dependencies
`config/` (paths, capture locations, keys), `core/`, `games/` (window and
process checks), `core/` (atomic preview-image writing). No storage, UI, or QML.

Docs: [capture-engine.md](../../docs/capture-engine.md), [replay-buffer.md](../../docs/replay-buffer.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
