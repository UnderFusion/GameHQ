# app

Composition root of `GameHQ.exe`: creates every service in `App::init()`, wires
them together and owns their lifetimes.

## Main classes
- `App` (`App.cpp`, plus `App_CaptureWiring.cpp`, `App_InputWiring.cpp`,
  `App_ShareWiring.cpp`, `App_UpdateWiring.cpp`) — startup order, desktop
  summon (`toggleDesktopWindow`, `releaseGameCursorConfinement`), exit
  (`requestExit` → `FramePumpService::shutdownForExit` → `quit` on
  `shutdownFinished`).
- `StartupManager` — per-user Windows Run entry, pointed at the launcher.
- `ReleaseNotes` — strict parser for the bundled release-notes document.
- `PackagedLocalizationProbe` — `--localization-assets-self-test` evidence.

## Threading
GUI thread only. Members are destroyed in reverse declaration order
(`App.h`); `~App()` detaches the callbacks that cross that order.

## Dependencies
Everything: this is the only module that knows all the others. Nothing
depends on `app/` except `ui/` (`StartupManager`, `ReleaseNotes`) and
`updates/` (`ReleaseNotes`).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
