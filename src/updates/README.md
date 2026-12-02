# updates

In-app update discovery, download and hand-off to `GameHQUpdater`.

## Main classes
- `UpdateService` — QML-facing update-check state machine.
- `GitHubReleaseSource`, `ReleaseCatalog`, `ReleaseInfo` — anonymous GitHub
  discovery and parsing (untrusted metadata).
- `VersionNumber`, `UpdateSchedule` — version compare, check timing.
- `UpdateDownloader` — signed manifest first, then the package.
- `UpdatePreflight`, `UpdateInstaller` — disk check, transaction hand-off.
- `ReleaseNotes` and `RemoteReleaseNotes` — bundled and remote notes for presentation.

## Threading
GUI thread (`QNetworkAccessManager`); the helper is a separate process.

## Dependencies
`localization/`, `core/` and `security/`.

Docs: [updater.md](../../docs/updater.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
