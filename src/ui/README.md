# ui

C++ side of the QML UI and the QML sources (`qml/`).

## Main classes
- `AppController` (+ `_Hdr`, `_Navigation`, `_Profile`, `_Settings`) — the
  single QML facade (`app`). Owns the one-thread HDR probe pool.
- `GalleryModel` — list model over the library (desktop and overlay each
  have one).
- `CaptureLibraryService` — capture commit, Recycle Bin delete of GameHQ
  captures (imported ones are kept), live thumbnails.
- `CurrentGameService`, `NavigationState`, `SettingsRouter`, `ShellActions`,
  `NativeDisplays`, `SteamInputHelper`.
- `qml/` — `Main.qml`, `OverlayWindow.qml`, `SettingsView.qml` and
  `settings/` pages, `components/`, `helpers/`, `themes/`, `Theme.qml`.

## Threading
GUI thread; the HDR probe runs on `AppController`'s pool and posts back.

## Dependencies
`config/`, `storage/`, `core/`, `capture/`, `localization/`, `input/`,
`config/` (startup registration), `updates/` (release notes), `sound/`,
`games/` and `diagnostics/`.
QML never calls Win32/WinRT directly.

Docs: [architecture.md](../../docs/architecture.md#qml-structure), [design-system.md](../../docs/design-system.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
