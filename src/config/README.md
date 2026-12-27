# config

Settings storage, data paths and one-time migrations.

## Main classes
- `ConfigManager` — `config.json` as flat dotted keys; `defaults()` is the
  built-in table, user values are sparse overrides; unknown keys survive saves.
- `ConfigKeys.h` — the only place a key is spelled in C++.
- `SettingsApplyPolicy` — live vs replay-buffer-restart classification.
- `SettingsCategories` — settings page → config groups for "Restore defaults".
- `CaptureLocations` — screenshot/clip roots, validation, managed roots.
- `Paths` — portable vs installed data locations; `databasePath()`.
- `LegacyMigration` — SavePlay/PlayHQ adoption; a legacy database that cannot
  be moved (with its sidecars) is opened in place.
- `PortableProfileImporter` — portable → installed profile import.
- `Brand.h.in` — generated from `src/ui/qml/Brand.qml`.

## Threading
GUI thread, except the stateless `CaptureLocations::isUsable`, which any thread
may call. `PortableProfileImporter` runs before `App` exists. Workers
receive plain path values, never a `ConfigManager`.

## Dependencies
`core/`, `localization/`, `security/` (importer only).

Docs: [storage.md](../../docs/storage.md), [extending.md](../../docs/extending.md#add-a-setting).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
