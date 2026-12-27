# updater

`GameHQUpdater` — static, Qt-free helper that installs and recovers updates
while the app and its Qt DLLs are being replaced.

## Main units
- `UpdaterMain` — modes `--dry-run`, `--stage`, `--apply`, `--recover`,
  `--confirm-health`.
- `UpdaterTransaction` — transaction file and caller identity.
- `UpdaterStaging` — signed minimum helper version, ZIP validation.
- `UpdaterSwap`, `UpdaterDataSnapshot` — journalled swap and rollback, data
  snapshot.
- `UpdaterHealth`, `UpdaterRecovery` — first-start health wait, phases,
  interrupted-update recovery.

## Threading
Single-threaded native process.

## Dependencies
`core/` (`UpdateMaintenance`, `UpdaterHandshake`, `DurableFile`,
`PathContainment`, `DllSearchPolicy`), `security/` (`gamehq_release_trust`),
miniz.

Docs: [updater.md](../../docs/updater.md) (helper modes table).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
