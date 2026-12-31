# Threading, lifecycle and shutdown

Which thread owns what, how GameHQ starts and stops, what the exit waits for,
which files it may delete, what survives a crash, and how errors are
reported. Everything here describes the current code under `src/`. This page
replaces the former `threading-and-shutdown.md`.

The rule behind every shutdown entry: **a worker that cannot be interrupted
safely is waited for, never abandoned.** No `QThread::terminate`, no "timeout
then delete" of an object a worker still uses. A wait that outlives its grace
period is reported through `ShutdownWait::untilDone` (`src/core/ShutdownWait.h`):
after 2 s the log names the dependency holding the exit, repeats every 5 s,
and records the total once it finishes. The two bounded exceptions are the Sony
HID reader ([section 3](#bounded-abandonment-sony-hid)) and the hardware encoder
([section 3](#bounded-abandonment-hardware-encoder)).

## 1. Threads

The GUI thread owns `App`, `AppController`, the QML engine, every model, `CaptureDatabase` and the config. Worker threads never touch QML or the database. They send results back with queued signals or `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.

| Thread | Owner / created by | Work | Back to the GUI thread |
|---|---|---|---|
| GUI (main) | `QApplication` in `src/main.cpp` | QML, tray, models, DB, config, notifications, XInput poll timer, Raw Input `WM_INPUT` (message-only window in `src/input/DualSenseDevice_RawInputWindow.cpp`), `IntegrationService` / `ExternalProviderHost` local sockets, `QNetworkAccessManager` users (updates, Discord webhook) | n/a |
| Frame pump worker (`QThread m_thread`) | `FramePumpService` (`src/capture/FramePumpService.cpp`) | `FramePumpWorker` is moved to it; `RoInitialize(MTA)`; all WGC/D3D11 work, segment recording, stale replay-cache sweep | Worker signals connected to the service (auto/queued); state signals carry a generation so stale ones are dropped |
| Segment prep thread (`QThreadPool`, one worker per recording) | `SegmentRecorder::startPrep` (`src/capture/SegmentRecorder.cpp`) | Completes the segment that just closed, then builds the next segment's MF writer | Atomic state flags; `joinPrep()` waits for them. Recording goes on meanwhile; only a save and `end()` wait for it |
| Hardware encoder (`std::thread`) | `EncoderThread` (`src/capture/EncoderThread.cpp`) | Every call into the reused H.264 encoder, which runs inside the graphics driver | The capture worker waits for each call, at most 5 s |
| Replay export (`ReplayExportTask : QThread`) | `FramePumpWorker::runExport` | Remux-concat of leased segments, thumbnail, `.part` publish | `QThread::finished` queued to the worker, which emits `clipSaved` / `clipFailed` |
| Game-audio drain (`std::thread`) | `AudioCapture::startDrainThread` (`src/capture/AudioCapture.cpp`) | Game (per-process) loopback only: drains WASAPI packets into a FIFO that `poll()` reads | FIFO; joined in `stop()` |
| Windows audio notifications (COM thread) | `AudioEndpointWatcher` (`src/capture/AudioEndpointWatcher.cpp`) | Notes a new default output under a mutex, nothing else | The frame pump worker reads the settled result twice a second and moves desktop audio over |
| Screenshot encode pool (`QThreadPool`, max 2) | `ScreenshotService` (`src/capture/ScreenshotService.cpp`) | PNG/JPG encode into a reserved `.part`, then publish | `captured` / `failed` emitted from the pool thread; the receivers live on the GUI thread, so delivery is queued |
| HDR probe pool (`QThreadPool`, one worker) | `HdrStatusMonitor` (`m_pool`, `src/ui/HdrStatusMonitor.cpp`) | Full HDR + encoder probe (`HdrCapabilities::query`, activates an encoder MFT) at startup and on the Settings button; display-only refreshes. A request during a running probe is coalesced into one follow-up | `invokeMethod` on the application object, guarded by `QPointer`; a stale generation is dropped |
| Capture scan pool (`QThreadPool`, one worker) | `CaptureScanner::scanAllAsync` (`src/storage/CaptureScanner.cpp`) | Directory walk and image thumbnail decoding against an index snapshot. It makes no DB calls | `invokeMethod(this, finishAsyncScan, Qt::QueuedConnection)`; DB writes happen in `apply()` on the GUI thread |
| Folder watch pool (`QThreadPool`, up to four workers that stay) | `CaptureFolderWatcher` (`src/storage/CaptureFolderWatcher.cpp`) | Opens each capture root and starts its change notification, since an offline share can stall; retries missing roots | `invokeMethod(this, opened, Qt::QueuedConnection)`; later notifications arrive on the GUI thread |
| Live thumbnail pool (`QThreadPool`, two workers) | `ThumbnailScheduler` (`src/storage/ThumbnailScheduler.cpp`) | Bounded decode jobs for committed captures | The library service validates the row before updating the galleries |
| Running-game check (`QThreadPool`, one worker) | `CurrentGameService` (`src/ui/CurrentGameService.cpp`) | One process snapshot, matched against the library games' executables | `invokeMethod(this, finishProbe, Qt::QueuedConnection)`; an answer from before the library or the front game changed is dropped |
| Process listing pool (`QThreadPool`, one worker) | `listRunningProcesses` (`src/games/GameDetector.cpp`) | Every process with its path, for the Playnite folder match | Mutex-guarded copy, renewed after 1 s of age; the GUI thread waits at most 100 ms, and only without a listing from the last 5 s. Never destroyed, so exit does not wait for it |
| Video thumbnail thread (`QThread::create`) | `ThumbnailService::ensureThumbnail` (`src/storage/ThumbnailService.cpp`) | MTA COM thread for the MF first-frame grab | Synchronous: the caller does `start()`, `wait()`, `delete` |
| Mouse hook thread (`std::thread`) | `MouseHookDevice::start` (`src/input/MouseHookDevice.cpp`) | `SetWindowsHookExW(WH_MOUSE_LL)` plus its own message loop; observes only and always calls `CallNextHookEx`. Installed lazily, only while a binding needs an extra mouse button (`MouseMonitorPolicy`) | Signals queued to the GUI thread, stamped with a hook generation |
| Sony HID readers (`std::thread` per pad) | `SonyHidReader::open` (`src/input/SonyHidReader.cpp`) | Overlapped HID reads | Per-reader `SonyReportQueue`: one queued drain outstanding at a time; reports with unchanged buttons and stick zones collapse, every edge is kept |
| Sony PnP scan pool (`QThreadPool`, one worker) | `DualSenseDevice::m_pnpScanPool` | CfgMgr topology scan for Sony pads | Queued result |
| WinMM worker (`std::thread`) | `WinMMDevice` (`src/input/WinMMDevice.cpp`) | Joystick sampling and the device rescan, both over plain HID reads (`src/input/HidJoystick.h`); no DirectInput or vendor driver code is loaded | Queued `drainSamples()` / `applyScanResult()` |
| GameInput dispatcher (`std::thread`) | `GameInputQtDispatcher` (`src/gameinput/GameInputQtDispatcher.cpp`) | Takes callback batches from `GameInputEventQueue` | Queued `eventsReady` |
| TDLib receive (`QThread::create`) | `telegram::TdJsonTransport::start` (`src/telegram/TdJsonTransport.cpp`) | Blocking `td_receive` loop (only in builds with Telegram Integrated) | Queued `received`, guarded by a mutex-protected target pointer |

Rules the code follows:
- Only the GUI thread touches QML, `AppController`, the models and `CaptureDatabase`. There is one named SQLite connection (`"gamehq"`, opened in `CaptureDatabase::open`). The portable importer opens its own short-lived connections before `App` exists.
- Worker lambdas capture values or shared results, never the owning QObject's members by reference. `ReplayExportTask` explicitly holds only its `SegmentLease` and value captures.
- Segment files used by an export are pinned through `SegmentLease`. Ring trimming and sweeps go through `SegmentLease::removeIfUnleased`.
- `CapturePublisher`'s reservation state and journal are guarded by a single `QMutex`, so encode and export threads can reserve names concurrently.
- `EventLoopStallMonitor` (`src/input/EventLoopStallMonitor.h`) logs GUI-thread stalls with a `Perf:` prefix: each one of 250 ms or more with the work that was running, shorter ones (50 ms or more) as one summary every five minutes. Periodic main-thread work names itself with `MainThreadScope` (`src/core/MainThreadScope.h`).
- GameHQ's own worker threads carry a `GameHQ ...` name: `setObjectName()` on a `QThread` or `QThreadPool`, `nameCurrentThread()` (`src/core/ThreadName.h`) in a native thread.

## 2. Startup order

### `main()` (`src/main.cpp`)
1. `dll_search::restrictSearchPath()` (`core/DllSearchPolicy.h`) runs first. Probe modes run before `QApplication` and return early: `--assert-version`, `--release-trust-self-test`, `--localization-assets-self-test`, `--hidhide-allow-self`.
2. `QApplication` is created (`setQuitOnLastWindowClosed(false)`, so the app stays in the tray), followed by `StartupLocalization`.
3. Optional `--import-portable` runs under the instance lock.
4. Update maintenance and recovery: an active update stops start-up with a notice (exit code 4). An interrupted transaction is handed to `GameHQUpdater.exe --recover` (or `--confirm-health`) before the instance lock is taken, and this process exits; an unrecoverable one exits with code 3. See [updater.md](updater.md).
5. Single instance: `QLockFile` `%TEMP%/gamehq.lock`. A second instance forwards its arguments through `IntegrationClient` and exits. `ApplicationMutex` is acquired next, for Setup and Uninstall.
6. `App app; app.init();` then `qtApp.exec()`. After leaving the scope that holds `App`, `session.marker` is removed.

### `App::init()` (`src/app/App.cpp`), in order
1. `Paths::ensureDirectories()` runs, then `Logger::install(Paths::logsDir())`. Startup fails if an essential directory cannot be created.
2. Previous-session check: an existing `session.marker` is logged and passed to `InputDiagnostics`. A fresh marker is then written.
3. `IntegrationService` is started.
4. `ConfigManager::loadOrQuarantine()` runs. A result of `Unrecoverable` aborts startup.
5. Localization loads: `LocaleRegistry`, `LanguageManager`, `LanguagePreference`.
6. `CaptureLocations` is created, then `CapturePublisher::setOwnershipJournal(<data>/pending-captures.journal)` and `StartupManager`.
7. `CaptureDatabase::open()` runs (startup aborts on failure). Then `CaptureScanner`, both `GalleryModel`s and `AppController` are created.
8. `ScreenshotService` sweeps stale screenshot `.part` files. `FramePumpService` sweeps stale clip `.part` files and starts the worker thread.
9. Tray, `GameInputFocusController`, `OverlayManager` and `NotificationCenter` are created. The config-quarantine notice, if any, is posted.
10. `UpdateService`, `HotkeyManager`, `SoundEngine`, `InputEngine`, `GameSessionPresetBinder` and `SteamInputHelper` are created, then Share (`share::Service`, Telegram wiring, external provider host).
11. QML `Main` loads (startup aborts if it has no root object). After that, `m_input->start()` arms input, except during post-update validation, where capture is put in `prepareForUpdate`.
12. `QTimer::singleShot(0)` triggers `AppController::rescan` (async scan) and `refreshHdrStatus` (queued onto the HDR probe pool, so it does not block the window).

## 3. Exit and shutdown

### Exit order
1. Tray *Exit* (`TrayIcon::quitRequested`) or `AppController::exitRequested` → `App::requestExit` (queued) → `FramePumpService::shutdownForExit`. `--smoke-test` takes the same path after 2 s.
2. The capture worker stops the pump. If a replay export is running, it quits its thread only after the export's `saveRequestFinished`; otherwise at once. Only one export can exist at a time (`ReplaySaveCoordinator.cpp`, the `m_exportBusy` refusal), so the pending export always reports back.
3. `QThread::finished` → `FramePumpWorker::onThreadFinished` on the worker thread: join the export, tear the pipeline down (recorder, encoder, audio, WGC), then `MFShutdown` and `RoUninitialize`.
4. `FramePumpService::shutdownFinished` → `QCoreApplication::quit` (queued). The event loop stays alive until here, so queued completions still run.
5. `exec()` returns and `App` is destroyed. The `~App()` body detaches callbacks that cross the destruction order: `GameDetector::setExternalContext(nullptr)`, `m_overlay->setNeutralHandoffSource(nullptr)`, the overlay's App-context connections, the controller's sound and screenshot pointers, and the QML retranslate hook.
6. Members are destroyed in reverse declaration order (`src/app/App.h`). QML (`m_engine`, declared last) goes first, then Share/Telegram, `IntegrationService`, `UpdateService`, `SteamInputHelper`, `NotificationCenter`, and then:
   - `~FramePumpService` waits for the worker thread through `ShutdownWait`.
   - `~ScreenshotService` waits for `m_encodePool` through `ShutdownWait`.
   - `~InputEngine` calls `shutdown()`: it disconnects consumers, stops the HidHide fix watch, then `MouseHookDevice::stop()` (`WM_QUIT` to the hook thread, which calls `UnhookWindowsHookEx`, then join), the GameInput dispatcher shutdown (join), and clears the pads (Sony readers and the WinMM worker are stopped in their destructors).
   - Overlay, `GameInputFocusController` (declared before overlay and input so it outlives both), then `HotkeyManager` (`UnregisterHotKey`), tray and `AppController` (which waits up to 5 s for the HDR probe pool and logs if it is still running; `~QThreadPool` then keeps waiting).
   - `~CaptureScanner` waits for `m_pool` before `CaptureDatabase` closes the connection.
7. `main()` removes `session.marker` and returns. Only now are the lock file and mutex released.

Worker threads are always joined before the objects they post to or read from are destroyed. A clip whose export finishes during shutdown is published on disk, but its queued `clipSaved` is never delivered, so it is not inserted by the save path. It is in the managed clips root, where the scanner indexes media.

### Workers

| Worker | Owner / thread | Stop request | Completion observed | Bound |
|---|---|---|---|---|
| Capture pipeline | `FramePumpService` → `FramePumpWorker` on its `QThread` | `shutdownForExit` (queued), interruption flag | `QThread::finished`; `~FramePumpService` waits via `ShutdownWait` | Waits for the steps below |
| Replay export | `ReplayExportTask` (`QThread`), joined by the worker | None: a remux is not cancellable | `QThread::finished` → queued result | 5 s grace, then keeps waiting (logged). A segment that returns 256 empty reads in a row fails the export instead of looping |
| Segment writer prep | `SegmentRecorder::m_prepPool` (1 thread) | None | `joinPrep()`, then `waitForDone()` in `end()` | One finished segment plus one writer creation |
| Reused hardware encoder (MFT) | `EncoderThread` | `close()` / `ShutdownObject` | `join()` | 5 s per call, then abandoned (below) |
| Per-segment encoder (sink writer) | Capture worker and prep thread | `Finalize` / `Release` | Call returns | Driver-bound; not interruptible |
| Audio drain | `AudioCapture::m_drainThread` | `m_stopDrain` + `SetEvent` | `join()` | Loop wakes every 20 ms |
| Screenshot encodes | `ScreenshotService::m_encodePool` (2 threads) | None: a started write always completes | `waitForDone` via `ShutdownWait` | One encode per thread |
| HDR probe | `HdrStatusMonitor::m_pool` (1 thread) | Waiting probes cleared | `waitForDone(5000)`, then `~QThreadPool` | One encoder activation |
| Library scan | `CaptureScanner::m_pool` (1 thread) | `m_cancel` checked per file | `waitForDone` via `ShutdownWait` | One file (video: one MF decode) |
| Folder watch | `CaptureFolderWatcher::m_pool` (up to 4 threads) | Waiting attempts dropped | `waitForDone` via `ShutdownWait` | One folder open per thread; an offline share can take its network timeout |
| Thumbnails | `ThumbnailScheduler::m_pool` (2 threads) | Waiting jobs dropped, `m_closing` | `waitForDone` via `ShutdownWait` | Two decodes |
| Running-game check | `CurrentGameService::m_pool` (1 thread) | None | `waitForDone` via `ShutdownWait` | One process snapshot |
| Sony HID reader | `SonyHidReader` worker | `stopEvent` → `CancelIoEx` | `doneEvent`, 500 ms | Abandonment handshake (below) |
| Sony PnP scan | `DualSenseDevice::m_pnpScanPool` | None | `waitForDone` via `ShutdownWait` | One CfgMgr scan |
| WinMM sampler | `WinMMDevice::m_worker` (`std::thread`) | `m_quit` + condition variable | `join()` | One HID read plus a scan |
| GameInput dispatcher | `GameInputQtDispatcher` (`std::thread`) | `stopAccepting()` wakes it | `join()`; at most one queued drain, dropped with the object | Immediate |
| Update download | `UpdateDownloader` on the GUI event loop | `abort` + `cancelled()` | Reply signals | No thread |
| Update helper | `UpdateInstaller` (detached process) | Helper protocol | Ready event | 15 s, then the install fails safely |

### Bounded abandonment: Sony HID

`SonyHidReader` may be left running at shutdown, safely. Its owner waits 500 ms for `doneEvent`. If the cancelled read
has not completed, the owner sets `abandoned` under `lifetimeMutex`, detaches
the thread and hands it ownership of its `Impl`. The worker frees `Impl` itself
once the kernel releases its buffer. Its callbacks check `abandoned` under the
same mutex, so nothing reaches the destroyed `DualSenseDevice`. The cost is a
leaked thread and handle if the driver never completes the read; it is
logged. Do not replace this with thread termination.

### Bounded abandonment: hardware encoder

NVIDIA's encoder (driver 617.42) can hang for good: one of its own threads
spins inside `nvEncodeAPI64` while it holds the lock every other encoder call
needs. Called directly, that froze the capture worker: no more recording, no
error, and no exit.

The trigger is `MFT_MESSAGE_COMMAND_DRAIN`, sent at every segment end while
another program encodes too. `HwH264Encoder::drain()` therefore waits for
NVIDIA's encoder to return its frames, which it does by itself, and sends the
command only when nothing arrived for 300 ms. Side by side under the same load,
the command caused 6 hangs in 1,722 segments and waiting none in 2,784. AMD's
encoder holds up to three frames back and still needs the command.

The time limit below stays for whatever else may stop a driver.

`EncoderThread` therefore gives every call 5 s (opening an encoder 15 s),
counted in 100 ms slices so that a PC that slept does not use them up. Then it
logs `the graphics driver's encoder did not answer`, detaches the thread and
hands it ownership of the encoder. `SegmentRecorder` discards the segment being
written, keeps everything before it and opens a new encoder, up to three times
per recording and only if the last one completed a segment; after that every
segment gets its own encoder. The cost is one leaked thread and encoder, and up
to one busy processor core until GameHQ closes, because the spinning thread
belongs to the driver. If the driver ever returns, the abandoned thread closes
the encoder and ends. Covered by `tst_encoderreuse`.

Closing has its own trap. After `Shutdown()` NVIDIA's encoder may still have a
work item queued that does not keep the encoder alive. Released at once on a
busy PC, it ran on freed memory and ended the program, with or without frames
inside. `HwH264Encoder::releaseMft()` therefore waits 100 ms at low priority
between `Shutdown()` and the last `Release()`. Do not remove that pause;
`closingWithFramesInsideIsSafe` in several processes at once
(`GAMEHQ_CLOSE_ROUNDS=250`) crashes within seconds without it.

### Not interruptible (waited for, by design)

- A Media Foundation remux (`ReplayExporter::concat`), the first-frame video
  thumbnail decode, and the per-segment encoder of a sink writer.
- A screenshot encode/write that has started.
- Driver calls: CfgMgr PnP scans.

A stalled one holds the exit and says so in the log. If measurement ever shows
one of them hanging in practice, isolate it (a child process) rather than
abandon it in-process.

### Shutdown tests

- `tst_shutdownwait`: a wait returns only after the work finished and logs
  past the grace.
- `tst_thumbnailscheduler`: a 2.4 s decode at destruction is completed, not
  abandoned; waiting jobs are dropped.
- `tst_captureacknowledgement`: a 4K screenshot still encoding when the
  service is destroyed is written in full.
- `tst_capturefilesync`: a scan cancelled at shutdown stops within one file.
- `tst_inputengineshutdown`, `tst_gameinputdelivery`: input teardown order and
  the GameInput hand-off.
- `tst_replayexporthardening`: a segment that never yields a sample fails the
  export instead of holding the worker.

## 4. Files GameHQ may delete

| What | Where | Rule | Source |
|---|---|---|---|
| Stale capture `.part` | Screenshot and clip base roots | Only paths listed in `pending-captures.journal`, under that root, not active in this process, a regular file (not a symlink), and older than 600 s. With no journal set, nothing is deleted. Any other `.part` (for example a browser download) is left alone | `CapturePublisher::sweepStale` |
| Failed reservation | Its own `.part` | `CapturePublisher::discard` after a failed encode or remux | `src/capture/CapturePublisher.cpp` |
| Replay segments `*_clip.mp4` | `<data>/replay-cache` | Ring trim; segments older than 600 s, or unreadable on restore, unless leased; empty per-game cache folders are removed | `SegmentRing::restore`, `sweepStaleReplayCache` (`FramePumpPipeline.cpp`) |
| User-confirmed capture delete | A GameHQ-made capture's file, then its thumbnail | Only rows with `source = GameHQ`. The file is moved to the Recycle Bin (`QFile::moveToTrash`); a failed move keeps the file and the row, with no fallback to a permanent delete. Then the row is soft-deleted (`deleted_at`) and the thumbnail removed. Imported or watched captures keep both file and row | `CaptureLibraryService::deleteItem` |
| Unusable thumbnails, rotated logs, `.update/*` artifacts, Share temp session folders | App data / package `.update` | GameHQ-owned locations only | `ThumbnailService.cpp`, `Logger.cpp`, `main.cpp`, `ShareSecurity.cpp` |

How it knows a `.part` is its own: `reserve()` creates `<final>.part` with `QIODevice::NewOnly` and appends the path to the journal before handing it out. `publish()` renames it to the final name (the rename never overwrites) and drops the journal entry. A `.part` left behind keeps its entry so a later sweep can remove it.

What it never does:
- Delete captures automatically. Media missing from disk is hidden through a session-only TEMP table (`missing_captures`) and shown again when it returns, with favorites intact (`CaptureDatabase.h`).
- Sweep, write into, trim or delete from watched (imported) folders. The scanner only reads them; thumbnails go to `<data>/thumbnails`.

## 5. After a crash

- **Detection:** `session.marker` still exists at the next start. App logs `previous session ended unexpectedly`, and the input diagnostics export reports it. No dialog is shown.
- **Replay ring:** when the buffer is re-armed, `SegmentRing::restore` re-adopts `*_clip.mp4` segments left on disk that are under 10 min old and pass `ReplayExporter::hasReadableVideo`. Segments this process finalized itself and nothing changed since are taken back without opening them. Empty or truncated segments are removed. On worker start, `sweepStaleReplayCache` removes segments older than 10 min.
- **Unfinished captures:** an encode or remux interrupted mid-way leaves only a `.part`, which the scanner ignores. It is removed by the journal sweep on a later start once it is 600 s old.
- **Database:** default SQLite journaling (no WAL pragma is set). `PRAGMA foreign_keys = ON`. Schema migrations run inside transactions with `PRAGMA user_version`. No integrity check runs at startup. See [database.md](database.md).
- **Config:** an unreadable `config.json` is renamed to `config.json.corrupt-<stamp>.json`, and GameHQ starts on defaults with a one-time warning notification. If the rename fails, startup is refused.
- **Interrupted update:** handed to `GameHQUpdater.exe --recover` before the instance lock is taken.
- **Crash dump:** `CrashDump::install` (`src/diagnostics/CrashDump.cpp`) runs right after the log is installed. An unhandled SEH exception (unhandled-exception filter), heap corruption (`0xC0000374`, which Windows only shows to a vectored handler) or `std::terminate` (terminate handler, exception code `0xE0000001`) writes two files from a pre-started writer thread, so it also works after a stack overflow. First `logs/gamehq-crash-YYYYMMDD-HHMMSS-<pid>.txt`: version, exception, thread name and that thread's call stack as `module+offset`. It uses only system calls and no process-heap allocation, because a heap crash leaves the heap lock taken for good; that same lock makes `MiniDumpWriteDump` hang, which is why several crashes left no dump at all. Then the matching `.dmp`: thread stacks, thread info and referenced memory, never full process memory (~100 KiB). Offsets into `GameHQ.exe` resolve with `addr2line -Cfe GameHQ.exe 0x140000000+offset` on the same build's symbols. The files of at most 5 crashes are kept; only names with that exact pattern are pruned. Nothing is uploaded. **Not covered:** fail-fast terminations (`RaiseFailFastException`, `__fastfail`) bypass every in-process handler; use Windows Error Reporting LocalDumps for those. If the logs folder is unwritable, nothing is written and the process still dies normally (writer wait capped at 10 s). Covered by `tst_crashdump` (real child-process crashes, including a damaged and a locked heap).

## 6. When a capture counts as valid

**Replay clip** (`FramePumpWorker::saveReplayOnWorker`, `runExport`, `ReplayExporter::concat`):
1. `saveGuard` checks that the buffer state allows a save, that the recorder is active, that no export is running, and that no update is pending.
2. `freezeRing` requires a non-empty leased snapshot, and `hasClosedMedia()` must report a closed segment inside the replay window.
3. A name is reserved under `<clips root>/<game>/Clips/` as `yyyy-MM-dd_HH-mm-ss[_N].mp4.part`.
4. `concat` fails the whole clip if any segment is unreadable or wrote no video samples, if audio presence differs between segments, if audio is required (the recorder has an audio track) and a segment lacks it or no audio samples were exported, or if `Finalize` fails. There is no minimum-duration rule beyond this.
5. Only after a successful `concat` does `CapturePublisher::publish` rename the `.part` to `.mp4`. Then `AppController::commitClip` inserts the row (`type = video`, `source = GameHQ`).

**Screenshot** (`ScreenshotService::encodeAndSave`): refused when 8 or more encodes or 256 MiB are pending. Otherwise it reserves, writes with `QImageWriter` to the `.part`, publishes after the writer closes, then calls `commitCapture`.

**Commit result** (`CaptureCommitOutcome`, `src/ui/CaptureLibraryService.h`):
- `Indexed`: a row was inserted, or the scanner already had one.
- `MediaOnly`: the file is on disk but there is no row. Toast: "Saved to disk, not in library".
- `Failed`: neither.

The scanner skips files newer than a 3 s settle time on watcher-triggered passes, so the service's own commit, with its executable path, lands first.

## 7. Errors and logging

- **Logger** (`src/diagnostics/Logger.cpp`): a Qt message handler writes `<ISO time> DBG|INF|WRN|ERR|FTL <message>` to `<data>/logs/gamehq.log`. It flushes every line, rotates at 8 MiB and keeps `gamehq.1.log` to `gamehq.3.log`. If the file cannot be opened, lines go to stderr.
- **Data directory** (`Paths::dataDir`): `<package>/gamehq-data` when `portable.flag` is present (dev builds: `build/gamehq-data`), otherwise `QStandardPaths::AppDataLocation`. See [storage.md](storage.md).
- **Categories:** none. There is no `Q_LOGGING_CATEGORY`. Code uses plain `qInfo`, `qWarning` and `qCritical` with a component prefix (`FramePump:`, `Capture:`, `DB:`, `Config:`, `MouseHook:`, `Perf:`) or a chain tag such as `ReplaySave[<id>]`, `Screenshot[<id>]` or `CaptureFeedback[<id>]`.
- **Result types:** `bool` plus a `QString* error` or `QString& error` out-parameter (for example `CapturePublisher::publish`, `IntegrationService::start`); outcome enums (`CaptureCommitOutcome`, `ConfigManager::LoadResult`, `ProcessIdentity::WaitOutcome`); result structs (`CaptureDeletionResult`, `Paths::DirectoryStatus`, `CaptureScanner::Delta`); `std::optional` in update parsing. `std::expected` is not used.
- **To the user:**
  - Capture outcomes reach `NotificationCenter` toasts through `App` (`postCaptureOutcome` replaces the receipt card for the same operation id), plus an `error` sound.
  - Replay rejection reasons are localized in `localizedReplayReason`.
  - Failures and media-only commits are shown even when success toasts are muted. They are not shown if notifications are disabled entirely.
  - Fatal `init()` failures are logged with `qCritical` and the process exits with code 1. Portable-import failures use a native `QMessageBox`.

### Logger cost

`Logger` writes synchronously on the calling thread. Each line is formatted
and UTF-8 encoded before the lock is taken; the lock covers one `write` and a
flush. The flush hands the line to the operating system before the call
returns, so it survives a crash of GameHQ (it is not an fsync: it does not
survive power loss). `QtFatalMsg` lines are written the same way before Qt
aborts.

Measured (`tst_logperf`, local SSD): one thread p50 about 10 µs and p99 about
45 µs per line; four threads logging at once p50 about 45 µs and p99 about
210 µs. Occasional millisecond spikes come from the disk. Hot paths log
lifecycle events only (device connects and disconnects, backend changes,
capture transitions), never per packet or per frame, so this cost is not on
an input or frame path. An asynchronous writer was therefore not added: it
would add a thread and a shutdown dependency, and it would risk losing the
last lines before a crash.

Residual risk: a disk that stalls for a long time (a hung network drive, a
long antivirus hold) blocks the thread that logs, and the other threads
waiting on the lock, for that long.

Rotation counts the encoded bytes actually written (CRLF included), so
`gamehq.log` rotates at 8 MiB on disk.

## See also
- [architecture.md](architecture.md)
- [capture-engine.md](capture-engine.md), [replay-buffer.md](replay-buffer.md)
- [storage.md](storage.md), [database.md](database.md)
