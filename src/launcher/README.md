# launcher

`GameHQLauncher` — the package's root `GameHQ.exe`, a static executable that
forwards its command line to `app\GameHQ.exe`.

## Main units
- `LauncherMain` — entry point.
- `LauncherCommandLine` — quoting rules (unit-tested, no `<windows.h>`).
- `LauncherLocalization`, `LauncherResources.h`, `LauncherStrings.rc` —
  localized error text with an English fallback.
- `UpdaterPromotion` — promotes a pending updater helper before launch.

## Threading
Single-threaded native process.

## Dependencies
`core/UpdateMaintenance` (compiled in). No Qt.

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
