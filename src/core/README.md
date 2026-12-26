# core

Small shared helpers with no dependency on UI, storage or platform services.
Several are Qt-free so the static launcher and updater can compile them.

## Main units
- `GameIdentity` — folder-safe names and identity keys (static library
  `gamehq_game_identity`, Qt Core only).
- `GamePins`, `WindowPlacement` — sidebar pins, window restore geometry.
- `ProcessIdentity` — wait for a process by id + creation time.
- `ApplicationMutex` — process-lifetime signal for Setup/Uninstall.
- `DllSearchPolicy` — restrict DLL search; call first in every entry point.
- `DurableFile`, `PathContainment`, `UpdateMaintenance`, `UpdaterHandshake` —
  update journals, path rules and app ↔ helper handshake (shared with
  `GameHQUpdater` / `GameHQLauncher`).
- `ShutdownWait` — bounded, logged waits for uninterruptible work.
- `MainThreadScope` — names periodic main-thread work for the stall monitor.
- `ThreadName` — names a native worker thread.

## Threading
Stateless or caller-synchronized; safe from any thread.

## Dependencies
None inside `src/`.

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
