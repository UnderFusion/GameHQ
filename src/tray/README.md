# tray

## Main classes
- `TrayIcon` — tray icon and menu (Exit → `App::requestExit`).
- `TrayStatus` — pure model: capture facts → one visible state + tooltip.
- `TrayIconRenderer` — icon composition for the three presentation modes.

## Threading
GUI thread.

## Dependencies
`config/`, `localization/`, `ui/`, `games/`, `capture/` (`ReplayBufferState`).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
