# storage

The capture library: SQLite metadata, scanning, folder watching, thumbnails
and game icons.

## Main classes
- `CaptureDatabase` (+ `_Bindings`, `_MappingPresets`, `_Migrations`) —
  `gamehq.db` facade, mutations, numbered migrations.
- `CaptureQueries` — read-only listings; `SqlTransaction` — scoped guard.
- `CaptureScanner`, `CaptureFolderWatcher` — async scan and per-root watch.
- `ThumbnailScheduler`, `ThumbnailService` — bounded live thumbnails, cache;
  `ThumbnailGate` — failure memory and recording throttle shared with the scan.
- `GameIconCache`, `GameMetadataBackfill`, `GameRowRepair` — icons and
  startup repairs.

## Threading
One named connection, used on the GUI thread only. The scanner walks
directories on a one-thread pool and returns a delta; the folder watcher opens
roots on a pool of its own; the thumbnail scheduler
decodes on two threads; video thumbnails use a short-lived MTA thread.

## Dependencies
`core/`, `config/`, `input/` (`BindingPattern` for binding rows),
`capture/` (`ReplayExporter` first-frame grab).

Docs: [database.md](../../docs/database.md), [storage.md](../../docs/storage.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
