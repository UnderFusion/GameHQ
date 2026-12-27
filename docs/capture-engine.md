# Capture Engine

> Related: [replay-buffer.md](replay-buffer.md) owns the replay ring, config, timing model and save rules; this page owns WGC capture, screenshots, the encoder and audio paths. Threads and shutdown: [threading-and-lifecycle.md](threading-and-lifecycle.md).

> Screenshots and replay use Windows Graphics Capture (WinRT, Windows 10 1903+). Both save the selected game's client area.
>
> **TOOLCHAIN (resolved dev.47): WGC runs on the project MinGW kit — no MSVC.** WGC is WinRT and MinGW can't build C++/WinRT (`cppwinrt`), but WGC has a raw-ABI path that doesn't need it: hand-declare the missing interface vtables/IIDs (`src/capture/wgc_shims.h`) and link the import libs mingw already ships (`windowsapp runtimeobject ole32 oleaut32 d3d11 dxgi dxguid uuid`). Every "requires MSVC / install VS Build Tools" note below is superseded.

## Screenshots

`FramePumpService` resolves the target and reads a recent WGC frame from the same worker used for replay. The worker crops the texture to the client area in physical pixels and tone-maps HDR frames to SDR. With replay off, a screenshot uses a short-lived window session without a recorder or audio capture. If the window cannot supply valid pixels, the request reports a capture failure.

The capture worker reads the texture into a `QImage`. The GUI thread reads format and quality settings, then emits `grabbed()` for shutter feedback. A `QThreadPool` worker writes the image to `<ScreenshotsRoot>/<Game>/Screenshots/`. The `captured()` signal drives the database, gallery and tray notification. JPEG defaults to quality 90. PNG uses low compression to keep encoding fast.

**Publication is atomic (0.6.36)**: `src/capture/CapturePublisher.{h,cpp}` reserves a capture's timestamped name by creating `<name>.part` *exclusively*, so the two encoder threads can never be handed the same path — the previous `exists()`-then-write check could. `QImageWriter` encodes into that `.part` file, which the scanner ignores (`kImageSuffixes` in `CaptureScanner.cpp`), and only a rename publishes it under the real name. A failed encode discards the reservation; a failed publish keeps the `.part` rather than exposing a truncated image, and `ScreenshotService`'s constructor sweeps `.part` files older than 10 minutes left by a crash. **0.7.8 routes saved replay clips through the same publisher.** `FramePumpWorker::saveReplayOnWorker()` reserves `<stamp>.mp4` before the export starts (a second save inside the same second gets `<stamp>_2.mp4`), `ReplayExporter::concat()` remuxes into the reserved `.part` — the MP4 sink writer truncates the reserved file, so the name stays claimed for the whole export — and `CapturePublisher::publish()` renames it into place. The previous code deleted the final path before renaming and again on failure, which destroyed an existing clip that happened to carry the same timestamp; no failure path deletes anything but its own reservation now. The clip's preview name comes from `CapturePublisher::companionPath()`, so it inherits the same `_2` and stays the `<clip base>_clip.png` pair `ThumbnailService::ensureThumbnail()` reattaches. `FramePumpService`'s constructor sweeps abandoned `.part` files under the clips root the same way. Backpressure is bounded too: a capture is refused with a `skipped()` reason once 8 encodes or 256 MB of retained frames are already queued, because the pool's queue is unbounded and a 4K frame is ~33 MB.

Triggers: DualSense Share **tap**, **Ctrl+Shift+S**, tray **Take Screenshot**. Gate: `capture.mode` (`only_in_games` default | `whitelist` | `always`). After a successful screenshot or replay save, the current-game UI state is refreshed from that committed game so a known captured title appears in the desktop and overlay `Game` section immediately. If the foreground check later lands on GameHQ, the overlay, or a mismatched game title, `CurrentGameService` can fall back to captured games whose stored executable path is still running.

In Settings → Capture, select **Whitelisted games** and add the executable that owns the game window. GameHQ remembers its full path, so two programs with the same filename can be allowed separately. Remove the entry and select the new executable if a game moves. In **Only in games** mode, Playnite can also identify a windowed game by its launched process, a child process, or the selected file action inside the game's installation directory.

**Known limitation**: native HDR JPEG XR output and its SDR companion pair remain separate work. The current HDR screenshot is an SDR PNG/JPEG produced through the same tone mapper as replay.

## Capture target

Foreground capture is the default. Enable **Background capture** in Settings to keep capturing the last eligible game while another app has focus. Focusing a different eligible game starts a new replay buffer. The tray can pin the last focused game or a recently seen game window for the session. A pin overrides the setting until it is cleared or the window closes.

Screenshots and replays share that target. A minimized window or a stalled frame stream pauses capture. The tray reports the game, whether it is pinned or in the background, and whether capture is paused.

Background and pinned replay sessions start with an empty buffer when they rearm. Foreground replay can recover recent segments for the same window and process instance. An export already in progress keeps its segments until it finishes.

## WGC frame pump (shipped in 0.5, MinGW raw-ABI)

`FramePumpService` (`src/capture/FramePumpService.{h,cpp}`) is the live frame source the replay buffer builds on. Because Qt's GUI thread is an STA (incompatible with `RoInitialize(MTA)` and a free-threaded pool), all WGC/D3D work runs on a **dedicated MTA worker thread** (`FramePumpWorker`); the GUI-thread front-end only relays arm/disarm/save requests. Pipeline: `D3D11CreateDevice(BGRA)` → bridge to WinRT `IDirect3DDevice` (`CreateDirect3D11DeviceFromDXGIDevice`, resolved from d3d11.dll via `GetProcAddress`) → `RoGetActivationFactory` → `IGraphicsCaptureItemInterop::CreateForWindow(hwnd)` → `IDirect3D11CaptureFramePoolStatics2::CreateFreeThreaded(device, B8G8R8A8UIntNormalized, 4, size)` (FP16 `R16G16B16A16Float` on the HDR path; 4 buffers so WGC does not drop frames while the segment writer rolls) → `CreateCaptureSession` → `StartCapture`. A **free-threaded pool** means no `DispatcherQueue` / no `FrameArrived` delegate: a `QTimer` (~16 ms) on the worker thread polls `TryGetNextFrame`; each frame's surface is QI'd to `IDirect3DDxgiInterfaceAccess`, `GetInterface(ID3D11Texture2D)` gives the raw texture, and `GetDesc` yields width/height/format. The pool is sized for the window at arm time: if a frame's `ContentSize` differs from the pool and the new size holds for 500 ms, the pump stops and requests a re-arm at the new size (`FramePump: capture content changed from WxH to WxH`). Only a frame the recorder needs, or one a screenshot waits for, is copied out of the pool. A window that stands still delivers no frames: the last picture is then recorded again a few times a second, so the footage continues without a re-arm. Only a minimised or hidden window pauses recording (`CaptureSessionState.h`). A failing `TryGetNextFrame` ends the session with a fault; `ReplayRetryPolicy` rebuilds it at once a few times and then waits longer after every further failure. Arming is automatic (`replay.auto`, master switch in Settings → Replay; no hotkey), gated by `capture.mode` like screenshots. Verified dev.47: a real 4K game (`3840×2160`, `DXGI_FORMAT=87` = B8G8R8A8_UNORM) pumped at a sustained ~60 fps with a clean start/stop, proving every hand-declared vtable slot is correct.

ABI shims live in `src/capture/wgc_shims.h` (supersedes `spike/wgc/wgc_abi_shims.h`). MinGW's g++ ignores `__declspec(uuid(...))` (harmless warning) — interfaces are driven through explicit `IID_*` GUID constants, not `__uuidof`.

### Windows capture border

Windows draws a yellow border around anything captured through WGC. Suppressing it is **not** something the app can decide on its own: it needs Windows 11 22000+ (for `IGraphicsCaptureSession3`), it needs the process to hold **Borderless capture access**, and the flag has to be set **before** `StartCapture`.

The trap is that `put_IsBorderRequired(false)` returns `S_OK` and `get_IsBorderRequired` reads back `false` **even when Windows is ignoring the flag** because the caller lacks Borderless access. Earlier versions logged "capture border hidden" off that HRESULT and were simply wrong.

`AppCapabilityAccessStatus` is an ABI contract with no mingw-w64 header, so its integers are **not** guessed — `tools/spikes/winrt_enum_probe.exe` reads them out of `Windows.Security.winmd` through `RoGetMetaDataFile` + `IMetaDataImport2`: `DeniedBySystem=0`, `NotDeclaredByApp=1`, `DeniedByUser=2`, `UserPromptRequired=3`, **`Allowed=4`**. (An earlier draft assumed `Allowed=0`, which would have decoded a hard system denial as a grant; `static_assert`s in `CaptureBorderState.h` and a focused test now pin the mapping.) On build 26200 this unpackaged install measures `Allowed`.

`src/capture/CaptureBorderState.{h,cpp}` is therefore the only place allowed to reach a verdict. It takes the OS build, the QI result, the access status and the read-back, and returns one of:

| State | Meaning |
| --- | --- |
| `Unsupported` | Pre-22000 build, or no `IGraphicsCaptureSession3`. Windows 10 always lands here — it can never report `Hidden`. |
| `Denied` | Supported, but the access request came back as anything other than `Allowed`, or the read-back still says the border is required. |
| `Unknown` | The OS build could not be read, the request was never made, or the setter/read-back failed — no evidence either way. |
| `Hidden` | 22000+, interface present, access `Allowed`, flag set **and** read back as suppressed. |
| `NotRequested` | This session started with `capture.hide_border=false`; no border probe, access request, setter or read-back was attempted. |

The verdict is logged once per session as `FramePump: capture border <state> (<detail>)` and surfaced on `FramePumpService` through the `captureBorderState` / `captureBorderDetail` properties. Access is requested once per process on the MTA worker thread with a bounded (~2 s) wait, so a silent broker can never wedge pipeline bring-up. The statics IID `{743ED370-06EC-5040-A58A-901F0F757095}` was read off the live activation factory via `IInspectable::GetIids()` rather than guessed, since mingw-w64 publishes no declaration for `GraphicsCaptureAccess`. `Hidden` states that Windows accepted and confirmed the suppression request, not that a human has seen the border disappear; the visual A/B on real hardware is a separate manual acceptance step.

Since 0.7.15, **Settings → Capture → Windows capture border** exposes
`capture.hide_border` (boolean, default `true`). It persists through the normal
config override path and Capture's restore-defaults action resets it to `true`.
The service snapshots the setting when dispatching each new WGC session to the
worker. Changing or resetting this key does not restart the replay buffer,
change the current session's border request, or rewrite its displayed verdict.
Disabling it skips all suppression calls for the next session, including the
access request. It also applies to WGC sessions used for HDR screenshots; GDI
screenshots are unaffected.

The Capture page shows **“Windows reports border suppression active. A visible
border may still remain.”** for `Hidden`, and plain explanations for unsupported,
denied, unconfirmed and not-requested states. Starting, stopping or failing a
session clears the previous verdict so it cannot be mistaken for the current
state. The nine new localization IDs live in the QML source, English catalog and
source manifest; translation state records the missing translations honestly.
The full extraction refresh, 15 translated catalogs and review/readiness artifacts
belong to p7-2. Other languages use the normal English source-catalog fallback meanwhile.
Real in-game visual acceptance remains p7-5.

## Save-replay export (shipped in 0.5)

The rolling segments (above) are the temporary **ring** in per-game `gamehq-data/replay-cache/<Game>/<media-format>/` folders. The folder fingerprint includes video dimensions/FPS and, when enabled, audio sample rate/channel count so a device or setting change cannot mix incompatible segments. `SegmentRecorder` keeps the newest whole segments within the replay window. Short segments closed by saves count by recorded duration when known. Empty segments are discarded. Segment filenames include milliseconds and a collision suffix because `snapshotForSave()` closes one segment and immediately opens the next. On **Share-hold** (or **Ctrl+Shift+E**), `saveReplay()` copies the current `CaptureLocations` clip root into the pump's MTA worker. dev.90: if the buffer is cold there is no past to save, so the request arms it instead of only reporting the failure (an explicit save outranks `replay.auto`, and it restarts the auto tick so the buffer still disarms when the game leaves the foreground) — the first hold starts recording, the next one saves. Once armed: `SegmentRecorder::snapshotForSave()` finalizes the in-flight segment, snapshots the ring, and reopens a new one (recording never stops); then `src/capture/ReplayExporter.cpp` remux-concats the ring into ONE standard MP4 in `<ClipsRoot>/<Game>/Clips/` using native compressed passthrough. Video copies H.264 samples and clones the native type so SPS/PPS reach the output avcC. dev.79 enables the AAC path again when `audio.enabled=true` and resets audio timestamps after each segment roll/snapshot. Device invalidation discards the incomplete segment and re-arms WGC/WASAPI against the current endpoint. dev.76 treats unreadable/skipped segments and writer failures as an export failure rather than committing a partial short clip. `ReplayExporter::grabThumbnail()` decodes the first frame to a PNG. `AppController::commitClip()` inserts the `type="video"` DB row + thumbnail and refreshes the gallery only after the final MP4 exports successfully; sound + notification fire then.

Replay save debugging is keyed by `ReplaySave[...]` in `gamehq.log`. The trace covers request state, snapshot segment paths/sizes, instant/final thumbnail timing, output path, per-segment video dimensions/fps/audio presence, video/audio sample counts, remux duration, output bytes, and explicit failure/success totals.

### Request chain (`CaptureRequest`)

A press mints one `CaptureRequest` (`src/capture/CaptureRequest.{h,cpp}`) at the
input edge: an id, the source that pressed (`controller`, `keyboard`, `mouse`,
`overlay`, `ui`, `tray`) and milliseconds since the first request of the run.
The id is the chain id in every stage line, so one press is one greppable chain:

```
ReplaySave[12 src=controller +4231ms]: accepted
ReplaySave[12 src=controller +4231ms]: armed generation=3 owner=7 game=Elden Ring
ReplaySave[12]: frozen segments=6 elapsedMs=41
ReplaySave[12]: exporting totalSoFarMs=88
ReplaySave[12]: published
```

The stages are `accepted`, `armed`, `frozen`, `exporting`, `published` and
`failed`. `accepted` is logged before any gate, and every early rejection in
`FramePumpService::saveReplay()` now logs `failed - <reason>` next to the
`clipFailed` it already emitted. Before this, those four rejections emitted the
signal and nothing else: a save that died there left no trace of the press at
all, which is exactly what "I pressed the button and nothing happened" looks
like in a log. Screenshots carry the same chain under `Screenshot[...]`,
including the `capture.mode` gate that silently skipped a press.

The chain id is minted at the press; the owners-table lease token
(`ReplayBufferOwners`) stays the internal id for save ownership and appears as
`owner=` on the `armed` line, so the two can be correlated without conflating
them.

## H.264 segment writer (shipped in 0.5; encoder reuse since #39)

`SegmentRecorder` (`src/capture/SegmentRecorder.{h,cpp}`) turns the frame pump's live BGRA D3D11 textures into rolling **~5-second fragmented-MP4** segments in `gamehq-data/replay-cache/`, encoded with Media Foundation's `IMFSinkWriter`. **No ABI shims** — unlike WGC, MinGW already ships the full MF surface; the only extra link libs are `mfplat mfreadwrite mfuuid mf`. Path: input `MFVideoFormat_RGB32` (== BGRA; top-down via a positive `MF_MT_DEFAULT_STRIDE`) → SinkWriter auto-inserts conversion/scaling as needed → `MFVideoFormat_H264`, container `MFTranscodeContainerType_FMPEG4`, HW transforms + real-time hint on, throttling off. One SinkWriter per segment (`Finalize()` + a new `<yyyy-MM-dd_HH-mm-ss-zzz>_clip.mp4` every `replay.segment_seconds`), PTS reset to 0 each file so the first frame is always an IDR keyframe and each segment is independently playable/crash-safe. Frames are read off the GPU through three `D3D11_USAGE_STAGING` textures on the MTA worker thread, throttled to `replay.fps`: each copy is mapped one frame later (honoring `RowPitch`), when it has normally finished, and the queue is emptied at every segment end. The source frame size and configured `replay.resolution` output cap are separate media types, so 4K games do not require a manual CPU downscale loop before H.264 encoding. Fed through the same auto-arm path. Validate a segment with `tools/check_mp4.py` (box-structure gate; no ffmpeg needed).

That SinkWriter path is the fallback. By default (`SegmentRecorder::setEncoderReuseEnabled`, on) the recorder keeps one hardware H.264 MFT (`HwH264Encoder`) for the whole recording session (#39): a GPU video processor converts each BGRA frame to NV12 at the encode size, and the encoder's output samples are written into each segment's passthrough video stream. If the GPU cannot produce NV12 or no hardware encoder accepts it, the log says `hardware encoder reuse unavailable (...)` and every segment builds its own SinkWriter encoder as above.

## Replay audio (shipped in 0.5; game-audio source since 0.8.0)

`AudioCapture` runs on the frame-pump MTA worker. `audio.source` (0.8.0) picks the source, resolved by `capture/AudioSourcePolicy`: `game` records only the captured game's process tree, `desktop` the default render endpoint, `off` nothing. The default `auto` means game audio on Windows build 20348+ and desktop audio before that; a persisted legacy `audio.enabled=false` keeps `auto` at off. A source change re-arms the buffer, and the cache fingerprint carries the source (`gameaudio-` vs `audio-`) so the two never share a ring.

Game audio is Windows application loopback, following Microsoft's ApplicationLoopback sample: `ActivateAudioInterfaceAsync(VAD\Process_Loopback)` with `PROCESS_LOOPBACK_MODE_INCLUDE_TARGET_PROCESS_TREE` for the PID that owns the captured window (from `GameDetector`, never an unverified launcher hint), an agile completion handler (`IAgileObject`), an explicit 48 kHz stereo float format (`GetMixFormat` is not implemented for this client), `LOOPBACK | EVENTCALLBACK | AUTOCONVERTPCM` and an event handle set before `Start`. The stream follows the process to whatever output it renders, so per-app output routing in Windows no longer matters, and nothing is injected into the game. Windows gives this client only ~10 ms of buffer, so game mode drains on its own MTA thread into a 2 s FIFO that `poll()` serves, so a worker stall shorter than that loses nothing (beyond it the oldest audio is dropped and counted). The process-loopback crash seen in dev.74 is attributed to the removed `AvSetMmThreadCharacteristicsW(nullptr)` call; the old path also lacked the agile handler and event handle.

Desktop audio uses default render-device loopback. WASAPI's `AUTOCONVERTPCM` and `SRC_DEFAULT_QUALITY` flags convert both sources to 48 kHz stereo float32, avoiding invalid surround masks and device rates unsupported by the AAC encoder. Captured interleaved PCM is timestamped from QPC and fed to `SegmentRecorder::writeAudio`, which creates an AAC stream in each fMP4 segment when audio is active. Packets carry the device QPC position from `GetBuffer`, so a stalled poll that drains several packets keeps exact timing. Audio shares the video epoch and advances on a continuous sample clock across rolls and snapshots. Loopback sends no packets while nothing plays; that is silence, not an error, so `SegmentRecorder::padAudioSilence` (called from every poll with 200 ms latency headroom) and the segment-tail fill keep the AAC track continuous in every segment. A gap longer than 2 s (sleep, a frozen capture) is treated as a stall, not silence: the audio clock re-anchors instead of encoding the whole gap as zeros, and audio that would land more than 2 s past the end of a segment whose video has not rolled yet is dropped until the next frame rebases it.

With a source selected, audio is never silently dropped and game audio never silently becomes desktop audio. `attachRecorder` tries `AudioCapture::start` three times 250 ms apart; if it still fails, or the AAC encoder rejects the audio input, the replay buffer fails with the reason for that source (`ReplayBufferState::gameAudioFailure()`, `gameAudioUnsupported()` on old Windows, or `audioFailure()` for desktop) and a save shows it (localized `gamehq.notification.replay_failed.reason_game_audio`, `reason_game_audio_unsupported`, `reason_desktop_audio`), even after the save re-arms the buffer. At runtime, endpoint invalidation re-arms at once; 30 consecutive unexpected read errors mark `AudioCapture::failed()` and re-arm, and after three such re-arms in two minutes the buffer fails explicitly and is retried after growing waits (`ReplayRetryPolicy`; a changed setting, sound output or display retries at once). When the Windows default output changes, `AudioEndpointWatcher` reports it and desktop audio moves to the new device inside the running recording. A recorder that loses its audio track mid-session also re-arms. Saving passes `ReplayExporter::Audio::Required`, so the exporter refuses a ring whose segments lack an audio track or audio samples; in every mode it refuses segments whose audio presence differs in either direction. Choosing Off records video-only clips.

Diagnostics: `AudioCapture` logs the captured endpoint's friendly name (and notes when the Multimedia-role default differs), and one summary line per session with packet count, captured seconds, silent/discontinuity/error counts, time to first packet and peak level in dBFS. No sample content is logged. Game mode logs `game process <pid>` as its endpoint. A game routed to a different output in Windows sound settings is only missed by the Desktop audio source.

Coverage: `tst_segmentrecorder` decodes saved clips for continuous audible stereo across rolls and snapshots, continuous in-sync audio across a packet-free silent stretch, and mixed-segment rejection in both orders. `realLoopbackToneReachesSavedClip` (opt-in, `GAMEHQ_AUDIO_E2E=1`, plays a -50 dBFS 1 kHz tone for 2.5 s) checks render endpoint -> WASAPI loopback -> recorder -> export -> decoded MP4. `realGameAudioRecordsOnlyTheGame` (same opt-in) starts `audio_tone_fixture` twice, a 1 kHz "game" on a non-default output and a 1.5 kHz "other app" on the default one, and requires the decoded clip to hold only the game's tone, plus no lost samples across a 400 ms worker stall. `gameAudioStartsAndStopsCleanly` always runs and repeats game-audio activation and teardown on a silent process. Confirmation with the reporter's game and device remains a separate acceptance check.

## Video

Frame pump (above) at 30 fps -> Media Foundation `SinkWriter` with hardware H.264 MFT when available (NVENC/AMF/QuickSync via MF), fallback software. Defaults 1080p30 at 14 Mbps (`replay.bitrate_mbps`). Audio from WASAPI application loopback (game audio) or desktop loopback, as configured, encoded as AAC. Segments written as fragmented MP4 (crash-safe); export = remux concat, no re-encode. Details: [replay-buffer.md](replay-buffer.md).

## Fallbacks

If WGC unavailable/fails: log; DXGI Desktop Duplication as a later monitor-capture fallback (not MVP scope).

## HDR detection, replay and SDR output

`HdrCapabilities` detects the active advanced-colour state and Windows SDR-white level per output. `internal.capture.experimental_hdr` defaults to `true`; on an HDR target the frame pump requests `R16G16B16A16_FLOAT`, normalizes the 80-nit scRGB scene values against that live SDR-white level, tone-maps through `GpuToneMapper` (`src/capture/hdr/`), and feeds BGRA8 to both the replay recorder and one-shot SDR PNG/JPEG readback. The recorder then converts BGRA8 to NV12 on the GPU for the reused hardware encoder, or hands RGB32 to the SinkWriter fallback (see the segment writer above). If the emergency fallback key is set to `false`, or the target is SDR, the existing SDR path remains unchanged.

Detection combines a fresh `IDXGIOutput6::GetDesc1` snapshot with the matching active DisplayConfig target. On current Windows, `DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2` supplies the explicit SDR/WCG/HDR `activeColorMode`; this avoids treating WCG/automatic colour management as HDR merely because the older combined `advancedColorEnabled` bit remains set. Windows 10 falls back to the legacy Advanced Color query, and DXGI PQ/BT.2020 is used only when DisplayConfig cannot report state. `BitsPerColor`, `MinLuminance`, `MaxLuminance` and `MaxFullFrameLuminance` come from DXGI. Outputs whose state cannot be queried report as unavailable rather than silently as SDR.

Encoder probe: `MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, ..., MFVideoFormat_HEVC)`, then each returned MFT is activated and offered an HEVC **Main10** output type (`MF_MT_MPEG2_PROFILE` — the same GUID the SDK also calls `MF_MT_VIDEO_PROFILE` — set to `eAVEncH265VProfile_Main_420_10`). Presence of an HEVC encoder alone proves nothing: plenty of hardware encodes 8-bit HEVC only, so the probe asks for the type it would actually use.

HDR is a runtime toggle, so display state is never treated as a permanent fact. `AppController::refreshHdrStatus()` performs a full probe at startup, whenever the display topology changes (`QGuiApplication::screenAdded`/`screenRemoved`/`primaryScreenChanged`), and from the **Settings → Advanced → Display HDR** Refresh button. A lightweight one-second watcher refreshes DXGI/DisplayConfig state without repeating the slow encoder probe; an actual change updates the Advanced page and re-arms the replay buffer to avoid mixed SDR/HDR segments. `FramePumpService::startPump` separately re-reads the monitor the capture target sits on, because a game can be on a different display than the one probed at startup. All lines are logged with the `Hdr:` / `FramePump:` prefixes and are included in the copied diagnostic summary.

### Immediate request receipt (0.7.18)

`FramePumpService::saveReplay(request)` and `ScreenshotService::capture(request)`
emit `requestAccepted(request, kind)` synchronously as their first operation,
before admission gates or capture work. App submits `capture_accepted` and an
informational request-received toast using the existing per-capture sound and
notification preferences. Receipt does not guarantee capture or saving; shutter,
saved, skipped and failure outcomes remain independent. No notification replacement
or operation queue is introduced.

`CaptureFeedback[id src=...]: ... submitted elapsedMs=N sound=B toast=B` records
request-to-feedback submission latency on the request's monotonic clock. This is
submission timing, not measured speaker output or first displayed frame. Disabled
feedback is recorded explicitly. The focused acknowledgement test uses both
controller and keyboard source labels with queued delivery to real service entry
points and checks receipt before update-gate rejection; real device/render/audio
latency must be measured separately.

App-level acceptance receipt (2026-09-09): an isolated portable harness linked the
built production App objects/resources, initialized App in its existing
post-update validation mode (input hooks stopped and capture gates closed), and
emitted the real InputEngine request signals. The unchanged App handler submitted
sound and toast with logged elapsed times of 9 ms / 2 ms for keyboard replay /
screenshot, and 0 ms / 1 ms for controller-labelled replay / screenshot. The
9 ms sample included the first toast load. Every acknowledgement preceded its
gate rejection; replay also posted a separate error toast. All four bounded
software receipts passed the 100 ms limit. This is not physical-device or
speaker/display acceptance. Receipt and temporary harness are retained under
`.claude-gui-temp/p3-1-app-receipt/`; log: `gamehq-data/logs/gamehq.log`.

### Replay thumbnails off the capture worker (0.7.18)

After freezing and reserving the clip name, the capture worker emits `clipSaving`
with an empty preview and starts the existing `ReplayExportTask`. That task owns
the segment lease while it decodes/scales/encodes both the segment fallback
preview and the final clip thumbnail. Preview decoding is a static value-only
helper, so it cannot access the worker's pipeline. Thumbnail paths still come
from `CapturePublisher::companionPath`, including collision suffixes; image writes
remain atomic through `ThumbnailService::saveThumbnail`. `clipSaved` carries the
finished thumbnail to the existing App/gallery commit path after clip publication.

The save-only `ReplaySave[id]: worker resumed elapsedMs=N` log measures the next
capture-worker event-loop turn from save entry, including freeze and reservation.
No frame-arrival or polling code is changed. The focused media fixture test times
the real export handoff and checks the published `_2` clip's decoded thumbnail and
gallery reattachment. Full active-recording save-to-frame-pumping timing remains
part of p7-3/M01, as specified by this item's validation profile.

Focused p3-4 receipt (2026-09-09): `tst_replaythumbnail` passed 3/3. The real
capture worker resumed its event loop 0 ms after export handoff while the segment
preview took 170 ms on the export task. The published `same-second_2.mp4` retained
its matching, decodable `same-second_2_clip.png`; gallery reattachment returned
that companion, and the pre-existing unsuffixed clip was unchanged. Evidence:
`.claude-gui-temp/p3-4-validation/receipt.txt`. This measurement isolates export
handoff; it does not claim a full live-recording freeze/roll budget.

### Notification operation identity (0.7.18, p3-2)

Capture outcomes now update the request's existing visible toast by CaptureRequest
id. Screenshot encoders capture that id by value; HDR propagates it through its
service continuation, and the single admitted replay export retains its id until
saveRequestFinished. A concurrent rejected request never overwrites that id.
See docs/notifications.md for visible-stack eviction and update semantics. This
supersedes the earlier p3-1 note about separate toast cards; final outcome signals
and sounds remain distinct from acknowledgement.
