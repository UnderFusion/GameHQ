# games

## Main units
- `GameDetector` (namespace) — current foreground window, capture-mode gate
  (`shouldCapture`), window/process identity checks, Playnite external match.
- `SteamAppLookup` — executable → Steam app via `appmanifest_*.acf`.

## Threading
Free functions. Called from the GUI thread and from the capture worker
(window and process checks). The full process listing is read on a worker
thread. The external context is set and cleared by `App`.

## Dependencies
`config/`, `core/`, `integration/` (`ExternalGameContext`).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
