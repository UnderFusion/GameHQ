# Extending GameHQ

Recipes for the changes contributors make most often. Each step names the file
that owns it; verified against `b19b3e9` (2026-12-02). Module overview:
[architecture.md](architecture.md#module-map). Threads and shutdown rules:
[threading-and-lifecycle.md](threading-and-lifecycle.md).

General rules:
- New `.cpp`/`.h` files are listed explicitly in `src/CMakeLists.txt` (no
  globbing); new tests are added to `tests/CMakeLists.txt`.
- QML never calls Win32/WinRT; it goes through `AppController` (`app`) or an
  exposed model.
- Run only the focused test targets for the change (`ctest -R '^tst_name$'`);
  see [dev-setup.md](dev-setup.md#tests).

## Add a setting

1. **Key.** Add a constant to `src/config/ConfigKeys.h`
   (`inline constexpr QLatin1StringView MyKey{ "group.my_key" };`). C++ never
   spells a key as a raw string.
2. **Default.** Add `{ ConfigKeys::MyKey, <value> }` to
   `ConfigManager::defaults()` (`src/config/ConfigManager.cpp`). Only user
   changes are written to `config.json`; the default stays in code.
3. **Apply policy.** Classify the key in `src/config/SettingsApplyPolicy.cpp`:
   `restartKeys` if the replay pipeline must be rebuilt, otherwise
   `liveKeys`. `tst_settingsapplypolicy` (`everyBuiltInDefaultIsClassified`)
   fails for an unclassified default.
   Then add its purpose line and run
   `python tools/testing/settings_reference.py`; `tst_settingsreference` fails
   while [settings-reference.md](settings-reference.md) is out of date.
4. **Restore defaults.** A key under an existing group prefix
   (`ConfigKeys::Group`) is reset with its page automatically. A key shown on
   a page that does not own its prefix goes into `SettingsCategories::keys()`
   (`src/config/SettingsCategories.h`).
5. **Side effects.** A plain value needs nothing more: QML writes through
   `app.setConfig(...)`, which saves and emits `replaySettingsChanged` for
   restart keys (`src/ui/AppController_Settings.cpp`); consumers read
   `ConfigManager::value()` or connect to `ConfigManager::valueChanged`. A key
   that drives an OS side effect or is owned by a delegate is routed in
   `SettingsRouter` (`src/ui/SettingsRouter.cpp`).
6. **UI.** Add the row to the page under `src/ui/qml/settings/`
   (`*SettingsPage.qml`) with the shared controls in
   `src/ui/qml/components/`. Read with `app.config("group.my_key", fallback)`
   — QML uses the string, not the constant. Every visible string follows
   [the i18n chain](#add-a-translatable-string-six-layer-chain).
7. **Tests.** `tst_configmanager` (defaults, persistence),
   `tst_settingsapplypolicy`. Document user-visible keys in the owning
   subsystem doc (for example [replay-buffer.md](replay-buffer.md#config)).

## Add an action

An action is a bindable application behavior (`global.*`, `overlay.*`,
`desktop.*`, `playback.*`).

1. **Catalog.** Add `{ QStringLiteral("scope.my_action"), Scope::…, {}, {}, bindable[, repeats] }`
   to `buildCatalog()` in `src/input/ActionCatalog.cpp`, and the matching
   label/description entry at the **same index** in `presentationSpecs()`
   (`QT_TRID_NOOP` ids with `//:` and `//%` markers). `ActionCatalog` is the
   single source of action identity, scope and label.
2. **Defaults.** Add keyboard (`k(...)`) and/or controller (`c(...)`) rows to
   `gamehqDefaultBindings()` in `src/input/DefaultBindings.cpp`. Defaults live
   only in code; `binding_overrides` and the preset tables hold user changes.
   If it replaces a Global action in a context, also declare it in
   `ContextOverrideCatalog.cpp`.
3. **Dispatch.** Add `{ "scope.my_action", &Self::handleMyAction }` to the
   table in `InputEngine::dispatchAction` (`src/input/InputEngine.cpp`) and
   implement the handler. A missing entry compiles but is a logged no-op.
   Global keyboard hotkeys reach the same action through `HotkeyManager`
   (`hotkeyTriggered`); only the three legacy global actions also have
   dedicated signals there.
4. **Strings.** The new label/description ids go through the
   [i18n chain](#add-a-translatable-string-six-layer-chain).
5. **Tests.** `tst_actioncatalog`; `tst_overlayinput` for overlay/desktop
   input contracts; `tst_bindingrelation` if the default could conflict with
   another binding. Behavior and gestures: [controller-input.md](controller-input.md).

## Add a Share provider

**Built-in (in-process).**
1. Subclass `share::Provider` (`src/share/ShareProvider.h`) under
   `src/share/providers/`. Implement at least `id()` (must pass
   `isValidProviderId`, `ShareTypes.h`), `displayName()` (localized),
   `capabilities()` and `start(job, request, target)`; override
   `requestTargets`, `cancel`, `availability()` or the saved-destination
   methods as needed.
2. Report only through `jobProgress` / `jobFinished`. Follow the rules in the
   header: touch only the request's file, `Sent` only after remote
   confirmation (`HandedOff` / `Unconfirmed` otherwise), never auto-retry
   after an ambiguous failure, never log tokens or URLs. Calls arrive on the
   GUI thread; long work is the provider's own asynchronous business.
3. Secrets go through `share::SecretStore` (`ShareSecurity.h`), never into
   `config.json`.
4. Register it in `App::wireShare()` (`src/app/App_ShareWiring.cpp`) with
   `m_share->registry()->add(new MyProvider(..., m_share.get()))`.
   Registration order is the order the Share dialog lists destinations;
   `ProviderRegistry::add` rejects null, invalid or duplicate ids.
5. Tests: a `tst_share<name>.cpp` alongside `tst_sharecore` and the existing
   provider suites.

**External (out-of-process).** No C++ change: implement
[share-provider-api-v1.md](share-provider-api-v1.md) over the same-user pipe
`GameHQ.Share.Provider.v1` (`src/share/external/`). The host only listens when
the user enables external providers (`ConfigKeys::ShareExternalProviders`).
Sample: `integrations/share-provider/sample_provider.py`; conformance:
`tst_shareexternalconformance`. Product rules: [share-platform.md](share-platform.md).

## Add a controller backend

Pick the shape that matches the OS API:

- **A new legacy-style backend** (polls or receives reports): subclass
  `Gamepad` (`src/input/Gamepad.h`), implement `start()` (returns `false`
  only on a hard setup failure) and `profile()`, and publish canonical edges
  with `publishControlPressed/Released` (control ids from `ControlId.h`).
  Construct it in `InputEngine` next to the Sony/XInput/WinMM pads and hand it
  to `InputEngine::attachGamepad`. Report its physical identity through
  `ProviderIntegration` (`observeLegacy`, `routeLegacySystemEdge`) so a press
  mirrored by another backend fires once; add a `ControllerProvider` value if
  needed.
- **Extend an existing backend behind its seam.** Sony Raw Input does every
  OS query through `RawInputApi` (`src/input/RawInputApi.h`); GameInput goes
  through `IGameInputApi` (`src/gameinput/IGameInputApi.h`, real
  `ProductionGameInputApi`, test `FakeGameInputApi`). Add the OS call to the
  interface and both implementations; never call Win32 directly from the
  backend logic.

Threading: reader threads never touch `InputEngine`. Hand events to the GUI
thread through a bounded queue with one drain outstanding (see
`SonyReportQueue`, `GameInputEventQueue` + `GameInputQtDispatcher`), and give
the owner a stop request and join (or the documented abandonment handshake)
in its destructor. Add the thread to
[threading-and-lifecycle.md](threading-and-lifecycle.md).

Tests drive the backend through its seam without real devices
(`tst_rawinputflood`, `tst_gameinputrouter`, `tst_gameinputdelivery`,
`tst_sonyreportqueue`). Device support and identity rules:
[controller-input.md](controller-input.md), [controller-compatibility.md](controller-compatibility.md).

## Add a translatable string (six-layer chain)

Skipping a layer fails `tools/i18n/ci.ps1` or a native test.

1. **Source marker.** C++: `NativeText::get(QT_TRID_NOOP("gamehq.area.id"), "English")`
   with a `//:` translator comment and a `//% "English"` line directly above.
   QML: `//% "English"` above `qsTrId("gamehq.area.id")`. `sync.py` scans
   `.cpp .cxx .cc .h .hpp .qml .js` under `src/`.
2. **Extract.** `tools/i18n/sync.ps1` (resolves `lupdate` from the pinned Qt
   kit) or `python tools/i18n/sync.py --root . --lupdate <kit>/bin/lupdate.exe`.
   It regenerates `i18n/extracted/` and adds unfinished entries to every
   `i18n/app/gamehq_*.ts`. Re-run it after translating.
3. **Translate the 15 catalogs.** Fill `<translation>` in every non-source
   catalog in `i18n/app/` (`en_US` is the source and is filled for you); drop
   any leftover `<oldsource>`. Follow `i18n/style/` and `i18n/glossary/`.
4. **State provenance.** `python tools/i18n/verify.py --root . --update-state`
   marks new ids in `i18n/state/translations.json`; set each to
   `status: contextually_reviewed` with `provenance {kind: agent, actor: …}`
   and `updated_at`, then run `--update-state` again.
5. **Review artifacts.** Each `i18n/quality/reviews/<locale>.json` needs a
   `coverage` entry per id (`decision: accepted`) and refreshed
   `reviewed.sha256` / `message_count` and `surfaces` hashes;
   `linguistic_qa.py` rejects a stale hash.
6. **Readiness.** `python tools/i18n/release_readiness.py --root .` (without
   `--check`), then `tools/i18n/ci.ps1 -Mode post-launch` (the CI mode).

`tst_localizationcatalog` no longer pins raw ID counts (replaced by sync
invariants in `0f3c250`): it requires every catalog's ID set to equal the
active source IDs, so an unsynced catalog fails it. Full workflow:
[localization/CONTRIBUTING.md](localization/CONTRIBUTING.md),
[localization/architecture.md](localization/architecture.md).

## Add an overlay panel

See the worked example in [architecture.md](architecture.md#extension-example).
