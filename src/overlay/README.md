# overlay

In-game overlay window mechanics: show without activation, foreground
acquisition, lifetime rules and the open/close evidence record.

## Main classes
- `OverlayManager` (+ `_Close`, `_ExternalApp`, `_GameWindow`, `_Probe`) —
  lazy `OverlayWindow.qml`, show/hide, remembered game window, exclusive
  GameInput policy request.
- `OverlayPresenter` — the only path that makes the window visible/topmost.
- `OverlayLifetimePolicy` — pure decision for foreground changes.
- `OverlayFocusTrace` — bounded open/close record.
- `ForegroundAcquirer`, `ForegroundApi` — foreground moves with retries over
  an injectable Win32 seam (also used by `App` for the desktop summon and
  cursor-confinement release).

## Threading
GUI thread.

## Dependencies
`gameinput/` (focus policy, neutral handoff), `input/`, `core/`.

Docs: [overlay.md](../../docs/overlay.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
