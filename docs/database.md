# Database (SQLite)

> Related: [storage.md](storage.md) (file layout, portable paths, legacy-name adoption, cleanup) and [threading-and-lifecycle.md](threading-and-lifecycle.md) (single GUI-thread connection, crash behavior).

Game display names are de-duplicated against their folder-safe form on startup and insert. `GameRowRepair` owns startup duplicate merging, and insert-time matching reuses the same display-name preference rule. This prevents managed-captures rescans from creating a second game row when a real title contains Windows-forbidden path characters, e.g. `The First Berserker: Khazan` saved on disk as `The First Berserker_ Khazan`.

When GameHQ detects a foreground game or saves a GameHQ-created screenshot/replay from one, `games.executable_path` is updated if Windows exposes the executable path and it differs from the stored one, and `GameIconCache` caches an icon as a PNG in `gamehq-data/game-icons/`. For MSIX/GDK package installs (e.g. Xbox app titles under `XboxGames\<title>\Content`), it first resolves the package's key art from its `AppxManifest.xml` or `MicrosoftGame.config` manifest; it falls back to the Windows shell icon otherwise. The cache key includes the extractor's format version, so upgrading the extractor re-extracts every cached icon once on the next startup rather than leaving old cache entries stuck on a lower-quality result. `AppController::games()` exposes that `icon_path` as `iconPath`; `CurrentGameService` also uses `executable_path` to keep the dynamic `Game` section attached to a captured game while that executable is still running, even if GameHQ or the overlay has foreground focus. Imported/rescanned captures without an executable path simply keep a text-only game row until the same game is detected in the foreground. `GameMetadataBackfill` can repair older rows from historical `gamehq.log` detector lines at startup.

A game gets a row from its first capture, or from the foreground when Playnite confirms the window is a game (`GameDetector::isConfirmedGame`). Covering the whole screen is not enough: a browser or video player does that too, under a new title for every page. Older versions stored each of those titles. `GameRowRepair::removeUnusedGames()` removes them once after an update: it keeps every row that a capture (deleted ones included) or mapping assignment refers to, or whose executable is pinned or has a game preset. It first copies the database to `gamehq.db.before-game-cleanup`, deletes in one transaction and then runs `VACUUM`. The `internal.unused_games_cleanup` setting records `removed` with the deletion and `done` after the file was compacted, so a failed or interrupted step is retried at the next start.

If an older row is missing executable/icon metadata, startup also checks prior `GameDetector` lines in `gamehq.log` and backfills matching game rows from those historical detections. Matching considers every title candidate the detector logged (window title, `ProductName`, `FileDescription`, executable name), not only the Steam name, so non-Steam titles (Xbox/MSIX, itch, standalone) recover an icon too; candidates are ranked (`fromExe` first, since a launcher shim can log the game's window title one line ahead of the real executable) and the whole log is scanned before any row is updated. This lets rows that existed before icon caching recover an icon without requiring a new capture or another foreground poll first.

After the numbered migrations, `CaptureDatabase::ensureGameMetadataColumns()` checks `PRAGMA table_info(games)` and adds `games.executable_path`, `games.icon_path` and `games.last_seen_at` with `ALTER TABLE` when an early database lacks them. These columns are part of the v1 `games` definition, so this repair does not change `user_version`.

File: `gamehq-data/gamehq.db` (`Paths::databasePath()`). Access via Qt SQL (`QSQLITE`) with `PRAGMA foreign_keys = ON`; the journal mode is SQLite's default (no WAL pragma is set). Keep queries short on the UI path; larger repair work should stay in helpers such as `GameMetadataBackfill` and `GameRowRepair`. Schema versioned with `PRAGMA user_version`; migrations run in `CaptureDatabase::migrate()` — one numbered `applyVN()` step per schema change, each in its own transaction, never edit past migrations. A database whose `user_version` is newer than `kCurrentSchemaVersion` is refused rather than opened. The startup repair pass (brand paths, duplicate collapse, path renormalization, game-row/metadata repair) runs inside a single transaction so a mid-run crash cannot leave the library half-repaired. It writes only rows whose value changes, so an unchanged library starts without a write, and it looks at the disk only for a path that points into another copy of the data folder (`Paths::MovedPathRepairer`). The two heavy one-time passes — `GameRowRepair::normalizeDuplicateNames` (O(n²) display-name scan) and `GameMetadataBackfill::run` (full `gamehq.log` rescan) — are gated behind the `internal.repairs_v1_done` sentinel in the `settings` table: they run once after an upgrade and skip on every later launch. The sentinel is written inside the same repair transaction, so it only persists if those repairs commit. `internal.screenshot_origin_done` gates one more: 0.8.3 beta 2 left its screenshots to the folder watcher, which lists every file as `Imported`. `GameMetadataBackfill::claimLoggedScreenshots` sets such a row back to `GameHQ` only when a kept `gamehq*.log` has GameHQ's own `Screenshot: saved` line for that path and byte size and the file was last written at that moment; without that proof the row stays `Imported`.

`CaptureDatabase` is the public storage facade for callers. Read-only capture/game listing and boolean lookup SQL lives in `CaptureQueries`, which resolves stored paths without checking the disk; `listGames()` keeps its result until the database changes, because the foreground poll asks for it every 1.5 seconds; mutations, migrations, and insert-time game resolution stay in `CaptureDatabase`.

## Migration history (current: v9)

| Version | Change |
|---|---|
| v1 | Base tables: `games`, `captures` (+ `idx_captures_game`, `idx_captures_created`), `settings`, legacy `bindings`, `folders`, `sound_settings`. |
| v2 | Adds `binding_overrides` + unique index `idx_binding_overrides_scope`. |
| v3 | Rebuilds `binding_overrides` so `device_group` also allows `mouse`. |
| v4 | Adds `binding_overrides.tap_count`; rewrites `double_tap` rows to `tap` + `tap_count = 2`. |
| v5 | Data only: in controller rows whose profile is a legacy `xinput.slot*` key, `gamepad.capture` triggers become `gamepad.view_back` (XInput's BACK bit was mislabelled). |
| v6 | Adds `controller_layouts`. |
| v7 | Data only: a controller Guide *press* override for Toggle Overlay becomes a single tap; profiles with a Guide press bound to another action get an explicit unbound row for the default Guide-hold `global.toggle_desktop`. |
| v8 | Adds the mapping-preset store: `mapping_presets`, `mapping_preset_rows`, `mapping_assignments`, `mapping_preset_sources` (see [mapping-presets.md](mapping-presets.md#11-storage-schema-v8--implemented-by-cpo-p02)). |
| v9 | Data only: converts valid `binding_overrides` rows into migration presets and assignments/sources ([mapping-presets.md](mapping-presets.md#6-migration-owned-end-to-end-by-cpo-p03)). Invalid rows are skipped and stay in `binding_overrides`; `user_version = 9` is written inside the same transaction as the completion marker. |

## Schema v1

```sql
CREATE TABLE captures (
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
  file_path      TEXT NOT NULL UNIQUE,
  type           TEXT NOT NULL CHECK(type IN ('screenshot','video')),
  game_id        INTEGER REFERENCES games(id),
  process_name   TEXT,
  window_title   TEXT,
  created_at     TEXT NOT NULL,            -- ISO 8601 UTC
  duration_ms    INTEGER,
  width          INTEGER, height INTEGER, fps INTEGER,
  codec          TEXT, bitrate INTEGER,
  is_favorite    INTEGER NOT NULL DEFAULT 0,
  source         TEXT NOT NULL DEFAULT 'GameHQ',  -- 'GameHQ' (managed roots) or 'Imported' (watched folders)
  thumbnail_path TEXT,
  deleted_at     TEXT                       -- soft delete
);
CREATE INDEX idx_captures_game ON captures(game_id);
CREATE INDEX idx_captures_created ON captures(created_at);

CREATE TABLE games (
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
  display_name   TEXT NOT NULL,
  process_name   TEXT UNIQUE,
  executable_path TEXT,
  icon_path      TEXT,
  created_at     TEXT NOT NULL,
  last_seen_at   TEXT,                     -- no longer updated while a game runs; nothing reads it
  is_whitelisted INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE settings (
  key   TEXT PRIMARY KEY,
  value TEXT
);

CREATE TABLE bindings (
  id          INTEGER PRIMARY KEY AUTOINCREMENT,
  device_type TEXT NOT NULL CHECK(device_type IN ('keyboard','controller')),
  input_code  TEXT NOT NULL,
  action      TEXT NOT NULL,
  press_type  TEXT NOT NULL DEFAULT 'tap' CHECK(press_type IN ('tap','hold','combo')),
  hold_ms     INTEGER
);

CREATE TABLE folders (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  path       TEXT NOT NULL UNIQUE,
  source     TEXT NOT NULL DEFAULT 'Custom',
  is_watched INTEGER NOT NULL DEFAULT 1
);

CREATE TABLE sound_settings (
  id         INTEGER PRIMARY KEY AUTOINCREMENT,
  event_name TEXT NOT NULL UNIQUE,
  enabled    INTEGER NOT NULL DEFAULT 1,
  volume     INTEGER NOT NULL DEFAULT 80,
  sound_file TEXT
);
```

## `binding_overrides` (created in v2, current shape since v4; read by the v9 migration)

```sql
CREATE TABLE binding_overrides (
  id             INTEGER PRIMARY KEY AUTOINCREMENT,
  device_group   TEXT NOT NULL CHECK(device_group IN ('keyboard','controller','mouse')),
  device_profile TEXT NOT NULL DEFAULT '',   -- device family/fingerprint scope; '' = every device in the group
  action_id      TEXT NOT NULL,               -- ActionCatalog id, e.g. "global.screenshot"
  slot           INTEGER NOT NULL DEFAULT 1 CHECK(slot IN (1,2)),  -- 1 = primary, 2 = secondary
  trigger_code   TEXT,                        -- canonical control id or key chord; NULL when unbound
  activation     TEXT NOT NULL DEFAULT 'press' CHECK(activation IN ('press','tap','hold','double_tap')),
  hold_ms        INTEGER,                     -- NULL/0 on a hold = use the configured default duration
  unbound        INTEGER NOT NULL DEFAULT 0 CHECK(unbound IN (0,1)),
  tap_count      INTEGER NOT NULL DEFAULT 1   -- v4: taps a 'tap' activation needs, 1-3
);
CREATE UNIQUE INDEX idx_binding_overrides_scope
  ON binding_overrides(device_group, device_profile, action_id, slot);
```

Built-in trigger defaults live in `src/input/BindingResolver`, never in the database. `binding_overrides` only holds explicit user changes — one row per (device group, device profile, action, slot) — so an empty table means every action uses its code-side default. Schema v3 widens `device_group` to include safe extra mouse buttons. The legacy v1 `bindings` table remains untouched and is superseded by `binding_overrides`; its seeded rows represented defaults rather than user choices and are not migrated. Since v8/v9, binding edits made through the preset-backed editor land in the mapping-preset tables rather than in new `binding_overrides` rows ([mapping-presets.md](mapping-presets.md)).

**Schema v4 — tap counts.** `tap_count` is added with a plain `ALTER TABLE ADD COLUMN` (no rebuild: no CHECK constraint and no index changes), and its `NOT NULL DEFAULT 1` fills every existing row with the "one tap" they all meant. The same migration retires the `double_tap` spelling — those rows become `activation = 'tap'`, `tap_count = 2`, so the count lives in one place instead of being half in a string and half in a column. The `activation` CHECK still lists `double_tap` so a database written by an older build keeps opening; nothing writes that value any more. `trigger_code` additionally carries serialized chord triggers (`chord:v1:<first>><second>`) — see [controller-input.md](controller-input.md#binding-patterns-trigger--gesture-model). A row that cannot be parsed back into a valid pattern is skipped at load, never executed.

## Hard rules

- **Favorites (`is_favorite = 1`) are never auto-deleted.** GameHQ does not automatically delete media files, and automatic library cleanup always excludes favorites. A user can explicitly remove an eligible favorite.
- **Unwatched-import cleanup is library-only.** `ImportedCaptureCleanup` hard-deletes eligible `Imported` rows, including tombstones, so adding a folder back can re-import its media. It protects current watched and managed roots even when offline, and checks both original and repaired portable paths. Folder changes and resets that could change the protected roots are blocked until the worker finishes. Unwatch and automatic cleanup commit together, and the scanner waits before starting another pass. Manual cleanup rechecks the preview. Only verified, unshared GameHQ cache thumbnails can be removed after the database commits.
- Deleting a capture from the UI (`CaptureLibraryService::deleteItem`) applies only to captures GameHQ made (`source = 'GameHQ'`); an imported or watched capture keeps both its file and its row. It runs file-first: (1) move the media file to the Recycle Bin (`QFile::moveToTrash`); if that fails, stop and keep the row and thumbnail — there is never a fallback to a permanent delete; (2) tombstone the row (`deleted_at`, via `CaptureDatabase::deleteCapture`); if that fails after the file is gone, log it as inconsistent and keep the thumbnail for a later rescan; (3) remove the thumbnail, best effort (a failure is only logged). Bulk deletes run the same per item and report removed / failed / inconsistent / imported-kept counts. The gallery asks for confirmation before deleting.
- Media missing on disk is never tombstoned. `CaptureScanner` lists it in the connection-local `temp.missing_captures` table, which every capture/game listing excludes; the row, its favorite flag and metadata stay in `gamehq.db`, and the key leaves the table as soon as the file is back (Recycle Bin restore, drive reconnected). Full scans (startup, *Rescan*, root changes) run through `CaptureScanner::scanAllAsync()`: the directory walk and thumbnail decoding run on a one-thread worker pool, only the database writes return to the GUI thread, and a request during a running scan is folded into one follow-up pass. Full scans rebuild the missing list; `CaptureFolderWatcher` (one subtree change notification per capture root, file/dir names only, 600 ms debounce) triggers `CaptureScanner::reconcileAsync()` for just the changed files and folders, or for a whole root when it cannot tell or too much changed. A root that is offline or lost is tried again in the background (2 s, doubling up to 60 s) and rescanned once it is back. Paths are matched to rows without regard to letter case, and a row keeps its stored spelling. Files modified in the last 3 s are left for a recheck so a capture GameHQ is still committing keeps its executable metadata.
- Imported (watched) folders are only read: the scanner never writes, moves or deletes files there, and a user delete leaves those files and their rows alone.
