# Another capture method — design

Status: **design only. Decision: do not build it.** Nothing here is implemented and
nothing is scheduled. This note exists so the question "what would a second capture
method cost?" is answered once, from the code, instead of being re-argued from memory.

Scope note: plain documentation, deliberately not a plan document. Published
behaviour is [capture-engine.md](../capture-engine.md); the replay path that consumes
frames is [replay-buffer.md](../replay-buffer.md).

## What is tied to one method today

Every live frame in GameHQ comes from Windows Graphics Capture (WGC). The binding is
not an interface — it is the private state struct `FramePumpWorker::Pipeline`
(`src/capture/FramePumpPipeline.h:25`), which holds WGC/D3D objects directly:
`ID3D11Device`, `IDirect3DDevice` (WinRT), `IGraphicsCaptureItem`,
`IDirect3D11CaptureFramePool`, `IGraphicsCaptureSession`
(`FramePumpPipeline.h:27-32`). The header says of itself that it is private to the
worker translation units and "not part of the FramePumpService API"
(`FramePumpPipeline.h:3-4`).

Two consequences follow:

- **Delivery is push-free.** The pool is created free-threaded and polled by a
  `QTimer` on a dedicated MTA worker thread (`FramePumpPipeline.h:33-34`,
  [capture-engine.md](../capture-engine.md)). Anything that *pushes* frames on its
  own thread needs a different delivery shape, not just a different object.
- **The frame contract is D3D11-first, not "pixels".** The polled surface is QI'd to
  `ID3D11Texture2D`; the pipeline then reads size/format, crops to the client area,
  and hands BGRA8 or FP16 to two consumers: the HDR tone-mapper feeding the rolling
  H.264 recorder (NV12 on the GPU, or RGB32 to the SinkWriter fallback), and the
  screenshot readback. A second method must produce a D3D11 texture, or the whole
  downstream would need a CPU-pixel path as well.

What is *not* tied to WGC: target selection (`CaptureRequest`), the capture-mode
gate, the arm/re-arm and restart budget, audio (WASAPI, independent), the segment
writer and the exporter. Those are already method-agnostic.

## The interface a second method would have to meet

| Concern | Required contract |
|---|---|
| Open | given an `hwnd` and a target size, produce one capture session; report a *reason* on failure, never a bare HRESULT |
| Frames | deliver `ID3D11Texture2D` on the worker thread, at the same ~16 ms poll cadence, with `GetDesc`-visible size and format |
| Size change | signal "content changed from WxH to WxH" so the existing 500 ms re-arm path runs |
| One-shot | serve a single screenshot frame through the same readback path |
| Liveness | report the same metrics map (frames, drops, fps, audio timing) and pause/lost events |
| Border | say honestly whether the capture border was suppressed (`CaptureBorder::State`), never off a setter HRESULT |

In practice that is one new class per method plus a `std::variant`-style selection
inside `Pipeline`, and the worker keep the existing publish/metrics surface.

## Cost

Small in lines, large in risk. The mechanical part — an interface, a second
implementation, a selection point — is a few hundred lines. The expensive part is
that the frame pump is the one place where a regression shows up as *corrupt or
missing footage*, not as a failed test: the WGC path is verified against a real 4K
game, and hardware acceptance is per-machine. Every downstream invariant (HDR
tone-mapping, A/V sync against a shared QPC epoch, crash-safe segments) currently
assumes a texture whose lifetime matches the pool. A fallback that silently produces
lower-fidelity frames would need its own verification campaign and its own
user-visible honesty about which method ran.

## Candidates, and why not now

- **DXGI Desktop Duplication.** Monitor-scoped, not window-scoped, so it cannot be a
  drop-in fallback for the window target GameHQ tracks; it would need its own target
  model. This is what [capture-engine.md](../capture-engine.md) already records as
  "a later monitor-capture fallback (not MVP scope)". Do not build.
- **GDI `BitBlt` readback.** The code for this already exists: `GdiReadback`
  (`src/capture/GdiReadback.h`) copies a rectangle of a device context into a
  `QImage`, with an injectable `Api` so tests can fail each call. It has **no
  production caller** — it is reachable only from `tests/tst_gdireadback.cpp`. It is
  a one-shot CPU path with no frame pool, no HDR and no timing, so it could back a
  degraded screenshot, never the replay buffer. Leave it where it is.
- **Windows Graphics Capture with a different item (monitor instead of window).**
  Cheapest option, because the object graph does not change — but it answers a
  different product question (capture a display, not a game), so it is a product
  decision, not a fallback.

## Decision and triggers to revisit

**Not worth building.** There is no reported case of WGC failing for a target
GameHQ already tracks, and a second method would add an unverifiable code path to
the riskiest part of the app. Reopen only on evidence:

1. a reproducible report where WGC fails on a supported Windows build for a target we
   already track, or
2. a product requirement for monitor-wide capture (which points at option 3 above,
   not at a fallback), or
3. the WGC path becoming unavailable to us — a Windows change, or a signing or
   packaging constraint.

Until one of those happens, the honest behaviour stays what it is today: if WGC
fails, log it and say so.

## Out of scope

Data-driven overlay panels (`src/ui/qml/components/InternalOverlayPanelHost.qml`, a
prototype) are the same kind of question — a configurable structure that nothing
asks for yet. Same answer: do not build until a real need is shown.
