# app

Composition root of `GameHQ.exe`: creates every service in `App::init()`, wires
them together and owns their lifetimes.

## Main classes
- `App` (`App.cpp`, plus `App_InputWiring.cpp`,
  `App_ShareWiring.cpp`, `App_UpdateWiring.cpp`) — startup order, desktop
  summon (`toggleDesktopWindow`, `releaseGameCursorConfinement`), exit
  (`requestExit` → `FramePumpService::shutdownForExit` → `quit` on
  `shutdownFinished`).
- `CaptureWiring` (`CaptureWiring.h`, `App_CaptureWiring.cpp`) — creates the capture
  services and connects their outcomes to the library, sounds and toasts; separate
  from `App` so `tst_capturewiring` can run it without the rest of the app.
- `PackagedLocalizationProbe` — `--localization-assets-self-test` evidence.

## Threading
GUI thread only. Members are destroyed in reverse declaration order
(`App.h`); `~App()` detaches the callbacks that cross that order.

## Dependencies
The composition root knows its services. No production service includes
`app/`. Windows startup registration belongs to `config/` and release
notes belong to `updates/`.

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
