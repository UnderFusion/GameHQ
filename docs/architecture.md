# Architecture

Current architecture reviewed on 2026-12-26 for 0.8.3. Each module
keeps one primary responsibility. Product behavior and earlier findings are
recorded separately. [Product specification](product-spec.md), [July audit snapshot](technical-audit.md)

## Module map

Every unit under `src/` (a `.h`/`.cpp` pair unless noted). `Foo_*` files are
translation-unit splits of class `Foo`; `*Internal.h` / `*Detail.h` headers are
private to those splits. Each folder also has a short `README.md` with purpose,
threading and dependencies. Recipes for common changes: [extending.md](extending.md).

### GameHQ.exe

| Module | Units | Role |
| --- | --- | --- |
| `app/` | `App` (+ `App_InputWiring`, `App_ShareWiring`, `App_UpdateWiring`), `CaptureWiring`, `PackagedLocalizationProbe` | Composition root and lifecycle, packaged-localization self-test |
| `ui/` | `AppController` (+ `_Navigation`, `_Profile`, `_Settings`), `HdrStatusMonitor`, `ReleaseNotesProvider`, `GalleryModel`, `CaptureLibraryService`, `CurrentGameService`, `NavigationState`, `SettingsRouter`, `ShellActions`, `NativeDisplays`, `SteamInputHelper`, `CaptureFeedback.h`, `NavigationCursor`, `WindowPlacementController`, `qml/` | QML facade (`app`), gallery model, capture commit/delete, current-game context, last-view memory, side-effecting settings, Explorer actions, native monitor list, Steam Input advice; QML views, components, settings pages and skins, one result per capture request, the shared mouse/keyboard/controller ring, window position across monitors |
| `overlay/` | `OverlayManager` (+ `_Close`, `_ExternalApp`, `_GameWindow`, `_Probe`, `OverlayManagerInternal.h`), `OverlayPresenter`, `OverlayLifetimePolicy`, `OverlayFocusTrace`, `ForegroundAcquirer`, `ForegroundApi` | In-game overlay window lifecycle, non-activating presentation, foreground-change policy, open/close evidence record, foreground acquisition with retries, Win32 foreground seam (also used by the desktop summon, including cursor-confinement release) |
| `notify/` | `NotificationCenter`, `ToastModel` | Non-activating, capture-excluded toast window and its model |
| `capture/` frame source | `FramePumpService` (+ `FramePumpPipeline`, private), `CaptureTargetSelector`, `CaptureSessionState.h`, `WindowCaptureGeometry`, `CaptureBorderState`, `GdiReadback`, `wgc_shims.h`, `FramePollPolicy.h` | MTA capture worker (WGC + D3D11), which window is followed, the states of one capture session, client-area crop, capture-border reporting, GDI screenshot readback, hand-written WGC ABI, when a silent window counts as a still picture |
| `capture/` screenshots | `ScreenshotService`, `CapturePublisher`, `CaptureRequest` | Encode pool, `.part` reservation/publish journal, one press → one traced request |
| `capture/` replay | `SegmentRecorder`, `SegmentTimeline`, `SegmentRing`, `GpuFrameReader`, `SinkWriterVideo`, `ReusedEncoderVideo`, `SegmentVideo.h`, `HwH264Encoder`, `SegmentLease`, `ReplayCache`, `ReplayPerformance.h`, `ReplayBufferState`, `ReplayBufferOwners`, `ReplayEncodeLimits`, `ReplayRetryPolicy`, `ReplaySaveCoordinator` (`.cpp`), `ReplayExportTask`, `ReplayExporter` (+ `ReplayExporterDetail.h`), `Fmp4Index` | fMP4 segment writing, frame and audio timing, footage ring, GPU scale and readback, per-segment and reused-encoder video, hardware encoder, export leases, buffer state machine and owners, encoder size gate, retries after a fault, save orchestration, export thread, remux-concat, bounded fMP4 box index, footage parked per window, disk-size estimate and dropped-frame limits |
| `capture/` audio | `AudioCapture`, `AudioSourcePolicy`, `AudioEndpointWatcher`, `wasapi_shims.h` | WASAPI game (process-tree) or desktop loopback, `audio.source` resolution, following the Windows default output, process-loopback ABI |
| `capture/` HDR | `HdrCapabilities`, `hdr/GpuToneMapper`, `hdr/HdrToneMapMath`, `hdr/HdrStateResolver.h` | Per-output HDR state and encoder probe (run off the GUI thread by `HdrStatusMonitor`), FP16 → BGRA8 tone mapping |
| `capture/` shared | `CaptureUtil.h` | HRESULT logging, QPC clock, stale replay-cache age |
| `input/` engine | `InputEngine` (+ `_Arbitration`, `_HidHide`, `_Mapping`), `Gamepad`, `ControllerArbitration`, `ProviderIntegration`, `GameInputRouter`, `CapabilityEventRouter`, `PhysicalControllerRegistry`, `ControllerIdentity`, `HeldControlTracker`, `OverlayInputPolicy`, `StickNav`, `GestureTiming`, `ButtonEdges.h`, `NavRepeater`, `RescanCadence.h` | Backend ownership and action dispatch, mirrored-backend dedupe, shared provider registry and router, physical identity, held state for the overlay handoff, overlay routing, stick-as-D-pad, gesture timing rules, mask-to-event edges, hold-to-repeat, slower scans of empty slots |
| `input/` backends | `DualSenseDevice` (+ `_RawInputWindow`, `_ReportDecoding`, `_SourceArbitration`, `DualSenseDeviceInternal.h`), `RawInputApi`, `SonyHidReader`, `SonyHidReaderPolicy.h`, `SonyReportQueue`, `SonyReportLayout.h`, `SupportedPads.h`, `XInputDevice`, `WinMMDevice`, `MouseHookDevice`, `MouseMonitorPolicy`, `HotkeyManager`, `SelectiveRawHidFallback` | Sony Raw Input reader behind its OS seam, opt-in direct HID reader with its coalescing queue, report offsets, known VID/PIDs, XInput and WinMM fallbacks, lazy low-level mouse hook, global keyboard hotkeys, selective Raw HID producer |
| `input/` bindings | `ActionCatalog`, `ControlId`, `DefaultBindings`, `BindingResolver`, `BindingRuntime`, `BindingPattern`, `BindingRelation`, `InputPatternRecognizer`, `ContextOverrideCatalog`, `ExtraButtonCatalog`, `RawHidBindingCatalog`, `StoredControllerBindings`, `BindingEditorModel` (+ `_AssignmentEditor`, `_Persistence`, `BindingEditorModelInternal.h`) | Action identity, canonical control ids, code-owned defaults, effective binding view, tap/hold/chord recognition, binding conflicts, contextual overrides, extra-button layouts, QML binding editor |
| `input/` mapping presets | `MappingPresetModel`, `MappingPresetMaterializer`, `MappingAssignmentResolver`, `GameSessionPresetBinder` | Preset library facade, migration and materialization, winner rule, game-session context ([mapping-presets.md](mapping-presets.md)) |
| `input/` diagnostics | `InputDiagnostics`, `InputRateMonitor`, `EventLoopStallMonitor`, `PerfTrace`, `HidCloakMonitor`, `SteamInputAdvice` | Probe and export, per-device rate accounting, GUI stall detector, slow-call reporting, HidHide cloak detection, Steam Input conflict logic |
| `gameinput/` | `IGameInputApi`, `ProductionGameInputApi`, `FakeGameInputApi`, `GameInputWrapper`, `GameInputEvent`, `GameInputEventQueue`, `GameInputQtDispatcher`, `GameInputFocusPolicy`, `GameInputFocusController`, `NeutralHandoff`, `NeutralHandoffRunner`, `IsolationCapability`, `StandardControlMap`, `GameInputLabelMap.h`, `GameInputRuntimeProbe.cpp` (separate probe executable) | Microsoft GameInput provider: runtime seam (real and fake), callback queue and Qt dispatcher, process-wide focus-policy owner, neutral-state release, isolation claims, control maps |
| `games/` | `GameDetector`, `SteamAppLookup` | Foreground game detection and capture gate; executable → Steam app from install manifests |
| `storage/` | `CaptureDatabase` (+ `_Bindings`, `_MappingPresets`, `_Migrations`), `CaptureQueries`, `SqlTransaction`, `CaptureScanner`, `CaptureFolderWatcher`, `ThumbnailScheduler`, `ThumbnailService`, `GameIconCache`, `GameMetadataBackfill`, `GameRowRepair`, `ImportedCaptureCleanup`, `PathScope.h`, `ThumbnailGate.h` | SQLite facade and migrations, read-only listings, scoped transaction, async library scan and folder watch, thumbnails, game icons, startup repairs, removal of imports from unwatched folders, folder-scope test, shared memory of failed thumbnails |
| `config/` | `ConfigManager`, `ConfigKeys.h`, `SettingsApplyPolicy`, `SettingsCategories`, `CaptureLocations`, `Paths`, `LegacyMigration`, `PortableProfileImporter`, `PortableProfileDestination`, `StartupManager`, `Brand.h.in` | `config.json` with sparse overrides, key constants, live vs replay-restart policy, page → group taxonomy, capture roots, data paths, legacy-name adoption (with in-place fallback for a locked legacy database), portable → installed import, generated brand header |
| `localization/` | `LanguageManager`, `LanguagePreference`, `LocaleRegistry`, `NativeText`, `StartupLocalization` | UI language selection and translators, Setup → app language hand-off, locale manifest, ID lookup with English fallback, translator installed before `App` exists |
| `share/` | `ShareService`, `ShareProvider`, `ShareProviderRegistry`, `ShareTypes`, `TelegramWiring`; `providers/` (`ClipboardShareProvider`, `DesktopHandoffProvider`, `DiscordDesktopProvider`, `DiscordWebhookProvider`, `DiscordWebhookStore`, `DiscordWebhookUpload`, `TelegramDesktopProvider`, `TelegramIntegratedProvider`); `external/` (`ExternalProviderHost`, `ExternalProvider`, `ExternalProviderProtocol`) | Share session orchestration, provider contract and registry, value types, built-in providers, out-of-process provider pipe |
| `telegram/` | `TdTransport`, `TdJsonTransport`, `TdRuntime`, `TdRuntimePin.h`, `TelegramAccount` | TDLib seam, receive thread, runtime loader and pin, account state machine (dormant unless built in) |
| `integration/` | `IntegrationService`, `LocalIntegrationServer`, `IntegrationProtocol`, `IntegrationMessage`, `IntegrationClient`, `LocalPeer`, `ExternalGameContext`, `BoundedFrameReader.h` | `GameHQ.Local.v1` pipe server and client (Playnite plugin, second-instance forwarding), framing, peer identity, external game sessions, bounded socket reads shared with the share add-on host |
| `updates/` | `UpdateService`, `GitHubReleaseSource`, `ReleaseCatalog`, `ReleaseInfo`, `ReleaseNotes`, `RemoteReleaseNotes`, `VersionNumber`, `UpdateSchedule`, `UpdateDownloader`, `UpdatePreflight`, `UpdateInstaller`, `UpdateFileWork.h` | Update-check state machine, GitHub discovery, release parsing, version comparison, check schedule, signed download, disk preflight, transaction hand-off to the helper, cancellable file work off the GUI thread |
| `security/` | `ReleaseManifest`, `ReleaseTrust`, `ReleaseTrustConfig.h.in`, `ShareSecurity` | Qt-free signed-manifest reader and Ed25519 trust, linked into GameHQ and GameHQUpdater (`gamehq_release_trust`); a separate Windows credential and session service for Share and Telegram |
| `sound/` | `SoundEngine`, `SoundLevels`, `SoundLoadTracker` | UI sound playback, volume rules, load bookkeeping |
| `tray/` | `TrayIcon`, `TrayIconRenderer`, `TrayStatus` | Tray menu, icon composition, status model |
| `core/` | `GameIdentity` (static library `gamehq_game_identity`), `GamePins`, `WindowPlacement`, `ProcessIdentity`, `ApplicationMutex`, `DllSearchPolicy`, `DurableFile`, `PathContainment`, `ShutdownWait`, `MainThreadScope`, `ThreadName`, `UpdateMaintenance`, `UpdaterHandshake`, `DatabaseSchema.h`, `MediaIdentity.h`, `Sha256`, `ThumbnailCachePath.h` | Shared domain helpers; several are Qt-free and also compiled into the launcher or updater, including the schema version shared by the app and the importer, file identity for reused names, and the one SHA-256 used by release checks |
| `diagnostics/` | `Logger`, `CrashDump` | File log with rotation, local minidumps |
| — | `main.cpp` | Process entry: DLL search policy, probes, update recovery, single instance, `App` |

### Separate executables built from `src/`

| Target | Units | Role |
| --- | --- | --- |
| `GameHQLauncher` | `launcher/` (`LauncherMain`, `LauncherCommandLine`, `LauncherLocalization`, `LauncherResources.h`, `LauncherStrings.rc`, `UpdaterPromotion`) + `core/UpdateMaintenance` | Static package entry point: forwards its command line to `app\GameHQ.exe`, promotes a pending updater |
| `GameHQUpdater` | `updater/` (`UpdaterMain`, `UpdaterTransaction`, `UpdaterStaging`, `UpdaterSwap`, `UpdaterDataSnapshot`, `UpdaterHealth`, `UpdaterRecovery`) + `core/UpdateMaintenance`, `core/UpdaterHandshake`, `gamehq_release_trust` | Static, Qt-free helper: `--dry-run`, `--stage`, `--apply`, `--recover`, `--confirm-health` ([updater.md](updater.md), helper modes table) |
| `GameInputRuntimeProbe` | `gameinput/GameInputRuntimeProbe.cpp` | Standalone check that the GameInput runtime resolves; never needed at startup |

## Dependency Rules

- QML talks to app state and commands through `AppController` and exposed models.
- `AppController` stays as the QML facade; helper classes such as `CaptureLibraryService`, `CurrentGameService`, `SettingsRouter`, and `ShellActions` handle capture-library, current-game, settings-key, and platform actions behind that API.
- `NavigationState` owns the last-view memory (which page, Settings category, gallery filter and per-game overlay category the app reopens on). It is pure logic over `ConfigManager` — no database, no QML — so the rules in docs/product-spec.md "Navigation memory" are unit-tested in `tests/tst_navigationstate.cpp`. `AppController` restores the gallery filter after the first scan, once the game ids it validates against exist.
- `WindowPlacement` (`src/core/`) decides where the desktop window reopens: plain rectangle logic over the saved geometry and the connected screens' work areas, so a monitor at negative coordinates restores unchanged and only a rectangle no screen can show is recentred (docs/product-spec.md "Window placement", `tests/tst_windowplacement.cpp`). `AppController::restoredWindowGeometry()` gathers the screens and the config; `Main.qml` applies the result and does no screen maths of its own.
- `SettingsRouter` owns the config keys that are not plain values: the startup toggle (an OS side effect that can refuse the change) and the capture roots (persisted by `CaptureLocations` itself). It performs the side effect and returns an outcome; emitting signals and rescanning stay with `AppController`. `SettingsApplyPolicy` centrally classifies every built-in key as live or replay-buffer-restarting; group resets classify only keys that actually changed and coalesce a mixed group to one restart.
- QML never calls Win32/WinRT directly.
- Visual values come from `Theme.qml` per [design-system.md](design-system.md).
- `overlay` owns window/focus mechanics.
- `input` decides controller routing between global actions, overlay, and desktop gallery.
- Settings use an observable configuration facade behind `AppController`; built-in defaults remain separate from persisted user overrides so individual groups can reset safely.
- C++ spells every `config.json` key through the `ConfigKeys` constants in `config/ConfigKeys.h`, never a raw string, so a typo fails to compile instead of silently falling back to the default. The key list there and `ConfigManager::defaults()` are expected to match. QML keeps using string literals (`app.config("capture.mode")`) — it has no access to the constants. `SettingsCategories` holds the page → config-group taxonomy that each page's "Restore defaults" uses.
- `CaptureLocations` resolves portable-aware screenshot/clip roots, validates changes, retains prior managed roots for safe rescans, and passes plain path values across worker boundaries.
- Win32/WinRT code stays in `.cpp` files where possible; headers should remain platform-clean unless the type boundary requires otherwise.

## Ownership and dependency direction

The composition root creates services and connects their lifetimes. The
capture, input, share and update wiring live in the corresponding
`App_*Wiring.cpp` files. The
desktop and overlay depend on the controller and model contracts. Domain
helpers stay below storage, capture, platform adapters and UI. Game identity,
input values and portable paths are Qt Core-only static targets shared by
GameHQ and its tests. The replay worker writes its export preview through
`core/AtomicImageFile.h`. Storage may consume the capture decoder to build
cached thumbnails, but capture does not depend on storage.
Startup registration belongs to `config/`, bundled notes to `updates/`,
GameInput event routing to `input/`, and share credentials to
`security/`, outside the release-trust target. The build's module contract
test checks the production include graph for direct and indirect cycles.
It also merges those dependency leaves back into their top-level `src/`
folders and reports the folder cycles the merge exposes: each one is listed in
`KNOWN_FOLDER_CYCLES` in `tools/testing/test_module_contract.py` with the
reason it is accepted, and a folder cycle missing from that list fails the
test.
The input value and observability units, header-only native text helper and
provider-neutral share values are separate dependency leaves.
[App composition](../src/app/App.cpp), [App wiring contract](../src/app/App.h), [Build graph](../src/CMakeLists.txt)

| Owner | Current responsibility |
| --- | --- |
| GUI dispatcher | QML, controller and gallery models, overlay native ownership, settings and the live SQLite facade. A model update follows the corresponding storage commit. |
| Capture worker | WGC, D3D, HDR processing and recording. COM and the media pipeline are started and torn down on the capture worker. A separate export task is joined before the worker's shutdown completes. |
| Screenshot encoding pool | Bounded PNG/JPEG work after readback, with completion reported to the GUI. |
| Library scan and thumbnails | The scanner gathers folder changes off the GUI thread and publishes a delta. GUI-owned storage applies reconciliation. The thumbnail scheduler bounds live decode work and checks for stale results before publishing. |
| Input producers | Backend readers publish events. The GameInput dispatcher bounds queued delivery and routes the drain to the GUI. Binding and overlay routing stay in the input engine. |
| Updater helper | Separate native process owns staged install, recovery and rollback. The running application provides its own health result. |

[Capture worker](../src/capture/FramePumpService.cpp), [Capture pipeline](../src/capture/FramePumpPipeline.cpp), [Scanner](../src/storage/CaptureScanner.cpp), [Thumbnail scheduler](../src/storage/ThumbnailScheduler.cpp), [GameInput delivery](../src/gameinput/GameInputQtDispatcher.cpp), [Shutdown contracts](threading-and-lifecycle.md#3-exit-and-shutdown)

## Decisions that affect extensions

- **Single-instance and updater ownership.** `QLockFile` decides instance
  admission. The application mutex reports process lifetime to Setup and
  Uninstall. The updater ties a handoff to its authorizing process, owns
  package replacement, and preserves recovery state until confirmed health
  and cleanup. [Application entry](../src/main.cpp), [Mutex contract](../src/core/ApplicationMutex.h), [Update lifecycle](updater.md)
- **Controller identity.** Physical controller identity, backend route and
  binding identity have distinct roles. Reuse the registry and binding
  normalization when adding a producer. The input engine consumes the routed
  events. [Physical registry](../src/input/PhysicalControllerRegistry.h), [Binding runtime](../src/input/BindingRuntime.h), [Controller guide](controller-input.md)
- **Asynchronous library work.** Carry paths, IDs and results across threads.
  The GUI-side library service owns commits and model publication. Thumbnail
  generation follows capture commit and must tolerate a deleted or changed
  row before its result returns. [Library service](../src/ui/CaptureLibraryService.cpp), [Gallery model](../src/ui/GalleryModel.cpp)
- **Overlay panels.** The surface owns activation, focus and input mode.
  A component receives explicit values and emits requests. Keep Win32
  window mechanics in the overlay C++ layer and avoid recurring work while
  a panel is inactive. [Overlay window](../src/ui/qml/OverlayWindow.qml), [Layout panel](../src/ui/qml/components/OverlayLayoutPanel.qml), [Presenter](../src/overlay/OverlayPresenter.cpp)

## Repository Layout

```txt
GameHQ/
|-- CMakeLists.txt        VERSION  CHANGELOG.md  README.md
|-- docs/                 technical documentation
|-- src/
|   |-- main.cpp
|   |-- app/ ui/ overlay/ notify/ capture/ core/ sound/
|   |-- input/ gameinput/ games/ storage/ config/ localization/
|   |-- share/ telegram/ integration/ updates/ security/ tray/ diagnostics/
|   `-- launcher/ updater/   separate GameHQLauncher / GameHQUpdater executables
|-- tests/                opt-in unit, integration and synthetic tests (-DGAMEHQ_BUILD_TESTS=ON)
|-- assets/
|   |-- icons/  installer/  release-notes/
|   `-- sounds/
|-- i18n/                 translation catalogs and localization state
|-- integrations/         Playnite companion plugin and share-provider samples
|-- third_party/          vendored GameInput and TDLib inputs
|-- tools/                i18n, test evidence, release-manifest, input-receiver and manual validation
|-- site/
|-- packaging/            guarded local/release package assembly
|-- out/                  git-ignored CMake/Ninja compiler workspace
|-- build/                git-ignored clean local portable package + data
`-- dist/GameHQ/           git-ignored clean release package
```

## Key Data Flows

**Screenshot.** InputEngine or hotkey → capture policy → GDI or HDR frame
readback → async image write → library commit → gallery publication and
capture feedback. Thumbnails are scheduled separately.

**Replay save.** InputEngine hold or hotkey → frame worker → ring lease →
export/remux → library commit and capture feedback. `clipSaving` is a
progress signal. Outcome comes through the saved or failed path.
[Capture wiring](../src/app/App_CaptureWiring.cpp), [Replay and capture engine](capture-engine.md)

**Overlay toggle:** InputEngine or hotkey -> OverlayManager show/hide -> foreground HWND remembered/restored -> QML overlay uses its own GalleryModel -> input routing follows overlay visibility.

**Desktop summon:** controller hold -> `App::toggleDesktopWindow` -> overlay hidden without returning focus, game window remembered as the return target -> `showWindow` + `ForegroundAcquirer` -> `App::releaseGameCursorConfinement` lifts a `ClipCursor` rectangle a game left behind (now and once more 250 ms later). The overlay never does this; it returns to the game.

**Current-game section:** FramePumpService foreground poll, OverlayManager about-to-show, or a fresh capture commit -> AppController facade -> CurrentGameService -> desktop/overlay sidebars show a `Game` section when the focused known game has captures. CurrentGameService keeps the last detected game through a short run of foreground misses and can fall back to captured games whose stored executable is still running (looked up on its own worker thread when the front window or the library changes, and again every 5 seconds while it holds a game, 30 seconds otherwise), so app/overlay focus or title drift does not make the row flicker.

## Threading Model

Details (which object lives on which thread, startup and exit order, what shutdown waits for, file deletion rules, crash recovery, error/logging conventions) live in [threading-and-lifecycle.md](threading-and-lifecycle.md). In short:

- UI thread: Qt/QML, AppController and its helpers, models, overlay/toast windows, tray, sound, hotkeys, Raw Input/XInput polling, folder watching, network checks, and most short DB calls.
- HDR probe: `HdrStatusMonitor` runs the full HDR and encoder probe on a one-thread pool, so startup and the Settings refresh never block on encoder activation.
- Frame pump (`FramePumpService`, a `QThread` with a moved worker): WGC frame pump, HDR tone mapping/readback, D3D access, and Media Foundation segment writing (`SegmentRecorder`). The recorder prepares the next segment on its own `std::thread`; `AudioCapture` drains game-audio loopback on its own `std::thread`; each replay export runs on a `ReplayExportTask` (`QThread`) owned and joined by the worker.
- Screenshot encoding: `ScreenshotService` thread pool (2 threads) writes PNG/JPEG after the SDR GDI grab or HDR readback.
- Library scan: `CaptureScanner` runs directory work in its one-worker pool. The live thumbnail scheduler has its own bounded workers.
- Input devices: `WinMMDevice`, `MouseHookDevice` (WH_MOUSE_LL), the opt-in `SonyHidReader`, and `GameInputQtDispatcher` each run one `std::thread` and hand events to the UI thread. Each Sony HID reader posts through a `SonyReportQueue` with at most one drain outstanding, so a GUI stall does not replay stale stick reports.
- Telegram Integrated (dormant unless built in): `TdJsonTransport` runs the TDLib receive loop on its own `QThread`.

Current DB access stays behind the storage API. `CaptureDatabase` owns the public database facade, mutations, and migrations; read-only capture/game listing SQL lives in `CaptureQueries`. Keep queries short on the UI path; if scanning or repair work grows, move that work behind a worker boundary.

## Stored state and command contracts

Configuration uses sparse dotted-key overrides and atomic saves. The
settings facade emits the individual value notifications and writes one
geometry batch. Replay restart notification follows the save attempt for
changed batch values. Configuration defaults and migration behavior are part
of the schema contract. [Settings facade](../src/ui/AppController_Settings.cpp), [Configuration storage](../src/config/ConfigManager.cpp)

Storage schema changes go through migrations. Keep supported portable path
forms and prior records readable. Protocol changes retain the transport and
version contracts for supported peers. Updater state names, health and
release signature semantics are maintained with their acceptance tests.
[Storage](storage.md), [Stored paths](../src/config/Paths.cpp), [Playnite protocol](integration-protocol.md), [Share protocol](share-provider-api-v1.md), [Updater contract](updater.md)

The proposed extension boundary builds on those existing integrations.
[Third-party modules ADR](adr/0001-third-party-modules.md)

## QML Structure

The desktop gallery entry point remains `src/ui/qml/Main.qml`, but presentational chrome is split into focused components:

- `components/DesktopSidebar.qml` owns the desktop navigation/sidebar presentation.
- `components/DesktopGalleryHeader.qml` owns the title and bulk-selection action row.
- `ui/WindowChrome` (C++) removes the native title bar while keeping the native frame, so resizing, snapping, shadows and animations stay with Windows. It answers hit tests from the QML items listed in `dragAreas` and `maximizeButton` and shows the hand cursor over drag areas. The client-area calculation goes through Qt's native event filter so Qt learns the margins; all other messages need the window-procedure hook, because Qt does not pass input messages to native event filters.
- `components/WindowControls.qml` owns minimize/maximize/close, `components/WindowHeader.qml` the optional header, and `components/WindowStylePicker.qml` the choice in Settings. `Main.qml` maps `theme.window_style` (`compact`, `seamless`, `raised`, `classic`) to them.
- `components/VersionPill.qml` is the version/update pill shared by the sidebar and the header.
- `components/DesktopGalleryGrid.qml` owns the desktop capture grid, empty state, and standalone scrollbar surface.
- `components/DesktopGalleryFooter.qml` owns footer hints and zoom controls.
- `components/DesktopEmptyState.qml` owns the no-captures prompt.
- `components/OverlaySidebar.qml`, `OverlayCaptureStrip.qml`, `OverlayPreview.qml`, and `OverlayFooter.qml` own the overlay's presentational panels.
- `components/MediaStage.qml` is the double-buffered still/clip stage shared by `OverlayPreview.qml` and the desktop `Lightbox.qml`. It owns the async decode-then-promote handoff (the previous capture stays painted until the next one reaches `Image.Ready`) and the media-player/end-of-media wiring. The rules that differ between the two surfaces — what the loader decodes, what paints behind a clip, whether the committed still clears on an empty target — are properties set by each caller.
- `components/OverlayActionMenu.qml` is shared by the overlay and desktop pad action menu.
- `SettingsView.qml` owns the settings category rail while focused page files under `ui/qml/settings/` own General, Capture, Replay, Input, Library, Sharing, Feedback, Advanced, and About content.
- Shared settings page, section, row, toggle, category, and combo controls live under `ui/qml/components/` and update from `AppController::configChanged`.
- `helpers/SidebarCategories.js` owns shared desktop/overlay category definitions (`categories()`) and the key→filter mapping behind them (`resolveFilter()`). Every sidebar — desktop mouse click, desktop pad nav, overlay pad nav — resolves a row through it and then applies the result on its own surface: the desktop via `AppController::setGameCategory`, the overlay via its gallery's `setFilter`. Both land on `GalleryModel::setFilter` with the same pair. Do not re-implement the `game` / `game_favorites` special cases in a sidebar.
- `themes/Skin.qml` declares the skinnable surface — colors plus font family, radii, border weight, motion and backdrop — with the Blue theme's values as defaults; the thirteen skins override from it, so an omitted token falls back to those valid base values. `Theme.qml` binds every token through the active skin (`Theme.skins` map, `Theme.skinOrder` for presentation), defaults fresh installs and unknown keys to Obsidian, and re-assigns `activeSkin` on `configChanged` (`theme.active_skin`), which repaints live. Spacing, font sizes and control sizes are deliberately NOT skinnable: a skin restyles, it must not re-lay-out. `components/ThemeBackdrop.qml` paints the window per `backdropStyle` (flat/gradient/wash/scanlines). See docs/design-system.md §0.
- `components/BulkSelection.qml` owns the bulk-selection state machine: the picked-path set, the range anchor, and the base snapshot a shift-extend replays against so dragging back over a range undoes it. It is deliberately pure — model queries and state, no sounds, focus moves, or dialogs. `Main.qml` instantiates it as `bulkSelection` and keeps the `window.bulkX()` API every caller already binds to, delegating and playing sounds around the call; `toggle()` and `selectAll()` return a bool so the caller picks the sound. Callers (grid, header, pad handlers) never touch it directly.

`Main.qml` still owns top-level desktop state, dialogs, and navigation helper functions; `DesktopGalleryGrid.qml` keeps the existing grid API exposed back to that owner.

Since 0.5.99 the grid takes no `host`. It is told what to show (`columns`, `zoomLevel`, `bulkMode`, `bulkIsChecked`) and emits what it wants done (`keyboardActivity`, `bulkToggleRequested`, `bulkDeleteRequested`, `bulkSelectAllRequested`), the same shape `DesktopGalleryHeader` already used. Two details are load-bearing: QML signal handlers run **synchronously**, which is what preserves the key-path order the direct `host.usingGamepad = false` write relied on (it must land before `input.handleKeyPressed()`); and `bulkIsChecked` is passed as a **predicate**, not converted to a signal, so the delegate's `checked` stays a real binding that re-evaluates when the selection changes.

## Refactor Direction

The current safe refactor wave is complete. The near-term target is not a rewrite; future cleanup should stay tied to concrete feature work or isolated pain points:

1. Keep using `core/GameIdentity` for all folder-safe names and identity keys.
2. Keep desktop/overlay sidebar category definitions in `ui/qml/helpers/SidebarCategories.js`.
3. Keep splitting QML along clear view boundaries before extracting behavior-heavy navigation.
4. Keep file actions and capture commit logic behind `CaptureLibraryService`.
5. Keep current-game foreground matching behind `CurrentGameService`.
6. Keep game icon caching in `GameIconCache`, log metadata repair in `GameMetadataBackfill`, duplicate game-row repair in `GameRowRepair`, and read-only capture/game listing SQL in `CaptureQueries`.

## Extension example

The layout options panel is a reproducible starting point for a new overlay
panel. Define the presentation in a component, pass in state and stable
option keys, and route requests through the overlay window. Register the
component in the QML module. Add tests for values, close behavior and focus
transitions at the owning layer. The existing fixture instantiates the
production panel offscreen and verifies row keys, values and footer hints.
[Panel source](../src/ui/qml/components/OverlayLayoutPanel.qml), [Module registration](../src/CMakeLists.txt), [Offscreen fixture](../tests/qml/tst_overlaylayout.qml)

In a test-enabled build configured as `out-evidence`, run:

```powershell
ctest --test-dir out-evidence -R '^tst_overlaylayout$' --output-on-failure
```

Use the clean-checkout commands for a broader verification receipt. Report
CPU/GPU or latency results with the workload and toolchain. Keep native
overlay, live capture and real-controller acceptance in their hardware
matrix. [Regression evidence](testing/regression-evidence.md), [Profiling recipe](audit/t45-profiling/README.md), [Hardware acceptance](testing/acceptance-matrix.md)
