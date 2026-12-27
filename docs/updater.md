# Update System

How GameHQ checks for new releases, downloads and verifies them, and installs
them safely while guaranteeing user data and the portable/installed choice
are never touched. This document is the design reference; see
[roadmap.md](roadmap.md) for the delivery phases and
[packaging.md](packaging.md) for how release archives are assembled.

## Goals and non-goals

- Users always know their current version and whether a newer stable release
  exists, without any action required.
- A one-click update never loses recordings, settings, or the portable
  marker, and a failed update always rolls back to a working install.
- The updater never touches a game in progress and never blocks capture.
- Out of scope for v1: auto-download without consent, delta patching,
  release channels beyond stable plus the opt-in beta channel, elevation/UAC,
  non-Windows targets.

## Canonical identifiers

These names are fixed by the Phase 0 decision item and must never be
reinvented elsewhere in code, docs, or scripts:

- Local IPC pipe name: `GameHQ.Local.v1` (see
  [integration-protocol.md](integration-protocol.md)).
- Release repository: `underfusion/GameHQ` on GitHub. Canonical project page,
  releases, and issue tracker are the GitHub repository, its Releases tab,
  and its Issues tab, respectively, until a real public website is deployed.
  No future domain is embedded before it is live.
- Release assets, three per release:
  - `GameHQ-<version>-win64-portable.zip` — fresh portable install, contains
    `portable.flag`. Never auto-applied by the updater; manual download only.
  - `GameHQ-<version>-win64-update.zip` — program-owned files only, plus
    `update-package.json`. This is what the updater downloads and applies.
  - `GameHQ-<version>-win64-update.zip.sha256` — checksum of the update zip.
- Helper executable: `GameHQUpdater.exe`, itself program-owned and shipped
  inside every release. Its self-updated replacement stages as
  `GameHQUpdater.pending.exe` before promotion (see Stage 8).

## Path ownership contract

The updater and its helper operate on a strict allowlist. Anything not
listed is never moved, replaced, or deleted.

**Program-owned (updater MAY replace):**

- `GameHQ.exe` (root launcher)
- `app/` (real executable, Qt/FFmpeg/MinGW runtime, QML)
- `README.txt`, `LICENSE.txt`, `THIRD_PARTY_NOTICES.md`, `licenses/`
- `GameHQUpdater.exe`

**User-owned (updater MUST NEVER touch):**

- `Captures/` — screenshots and clips
- `gamehq-data/`, `saveplay-data/`, `playhq-data/` — config, database,
  thumbnails, logs
- `portable.flag` — see the four-never rule below

### `portable.flag` four-never rule

The release update zip does not legitimately need `portable.flag` (only the
portable *install* zip does), but packaging must be treated as adversarial
input to the swap step regardless. The flag is:

1. Never installed — stripped from staging before any file is applied.
2. Never deleted — an existing flag survives every update.
3. Never backed up as part of a rollback set — its state is not part of the
   transaction.
4. Never touched even if stripping regresses — the swap step works from a
   positive allowlist of program-owned paths, so an unlisted file can never
   move regardless of what staging contains.

The user's pre-update state (flag present or absent) must be bit-for-bit
identical after any update, successful or rolled back.

## Update flow overview

1. **Discovery** — `UpdateService` asks the GitHub Releases API for the
   latest stable release, compares it against the installed `VERSION`, and
   surfaces a non-modal banner and a distinct About-sidebar state when a newer
   stable release exists. Automatic
   checks run two seconds after every startup and hourly while GameHQ runs;
   the startup check bypasses the previous successful-check timestamp. Network
   requests are asynchronous and automatic failures do not open a dialog. A
   precise hourly timer is restarted after each completed check, including a
   manual check, so an early timer wake cannot skip another hour.
   `updates.check_automatically` (default on)
   lets the user turn automatic checks off entirely; `updates.skipped_version`
   suppresses the banner for a release the user dismissed with "Skip this
   version" until a newer one ships. Manual "Check now" (Settings → About)
   always bypasses the hourly interval and surfaces real errors. A compact banner
   lives only in the desktop gallery window (`Main.qml`), never in
   `OverlayWindow.qml`, so it cannot appear over a running game or the pad
   overlay. Its details action opens the update-aware About / What's New modal
   directly on the complete changelog. Update, Remind me later and Skip version
   actions sit above links for the available, installed and recent releases.
   The compact About card shows Skip version only while the update service is
   in `UpdateAvailable`; progress and failure states keep that action hidden.
   The banner keeps only concise progress, cancel, install and dismissal controls.
   Its Install and restart action calls `downloadAndInstall()`: one click
   downloads, verifies and then starts the normal install handshake. The same
   one-click action drives the dialog's update card, while the compact About card
   keeps a download-only button. Banner and dialog share `UpdateProgressBar` so a
   download started in either place shows its progress in both.
   Discovery only locates candidate URLs; it never establishes trust. A release
   that does not publish both `gamehq-release.json` and `gamehq-release.sig`
   is skipped, because nothing could authorise it.
   **Command policy:** `UpdateService` itself enforces which command may run
   in which state; QML enablement only mirrors it. Discovery commands
   (`checkNow()`, `skipVersion()`, `downloadUpdate()`) run only from `Idle`,
   `UpToDate`, `UpdateAvailable` or `Failed`, and are ignored while a check,
   download, verified package (`ReadyToInstall`), preparation, quiescence,
   installation or pre-install revalidation owns the service - a GitHub
   cooldown no longer resets an active state to the offer. A channel change in
   those states is recorded and its check deferred; the pre-install
   revalidation is pinned to the channel the package was accepted on.
   `cancelDownload()` acts only on `Downloading`, `installAndRestart()` only on
   `ReadyToInstall`, and a revalidation answer that arrives after its
   preparation was cancelled is discarded, never treated as an approval.
   **Beta channel:** `updates.include_betas` (default off; Settings → General
   and Settings → About) also admits GitHub pre-releases tagged
   `v<VERSION>-betaN`. A pre-release with any other tag, or a `-betaN` tag
   published as a full release, is never offered on either channel. Releases
   are ranked by identity, not `VERSION` alone: `0.7.10-beta1 < 0.7.10-beta2 <
   0.7.10`. The installed identity is `VERSION` plus the build's
   `GAMEHQ_PRERELEASE` suffix, so a beta install sees the next beta and the
     final stable release. The same preference is available in the About/What's
     New popup's Quick Actions, General and About settings. Both channel changes
     request fresh discovery, coalesced behind the five-second request guard,
     any active check and GitHub cooldown. Turning the channel off withdraws an
     offered (not yet downloading) beta. An installed beta never downgrades to an
     older stable version: it waits for an eligible stable release and can upgrade
     to stable of the same product version. Betas use the same
   production manifest key, so they install through the normal trust path.

   The page-reading half lives in `updates/ReleaseCatalog.{h,cpp}` so it can be
   tested without a network (`tst_releasecatalog`):

   - **Paging.** The repo publishes `playnite-v*` plugin releases alongside app
     tags, so `/releases/latest` cannot be trusted and a small page can contain
     no app release at all. Requests use `per_page=100` and fetch at most three
     pages, stopping as soon as an installable app release is found or a short
     page proves there are no more. The conditional `If-None-Match` header is
     only ever sent for page 1, since the ETag describes that page.
   - **Cache.** An ETag is only sent when there is a cached release it refers
     to. Priming just the ETag across a restart made the first check answer 304
     and resolve to "up to date", hiding a genuinely available update; a 304
     that arrives with no cached release now triggers exactly one unconditional
     re-request. `internal.updates.last_check_utc` is also read back at startup
     (`App::wireUpdates()`) for periodic scheduling; it never suppresses the
     fresh startup check.
   - **Rate limits.** GitHub's primary limit sends `x-ratelimit-remaining: 0`
     and its secondary limit sends `Retry-After` with no counter; both are
     honoured, with the reset time derived from whichever header is present. A
     bare 403/429 with neither header stays an ordinary error — treating it as
     a limit would silence update checks for everyone behind a shared address.
   - **Cooldown.** A reported limit used to be forgotten immediately, so the
     hourly wake asked again into a budget that was already spent.
     `updates/UpdateSchedule.{h,cpp}` (tested by `tst_updateschedule`) turns the
     reset time into a cooldown — 15 minutes when GitHub declines to say when,
     or when the reset it gives has already passed. It is persisted to
     `internal.updates.next_allowed_check_utc`, so restarting GameHQ is not a
     way to bypass GitHub's limit, and it outranks both startup and hourly checks. Automatic checks
     stay silent during a cooldown; a manual check reports the retry time
     instead of firing a request that cannot succeed. Any non-limited answer
     clears it. Logs distinguish startup and periodic requests, disabled
     automatic checking, recent-check intervals and GitHub cooldowns.
   - **Overlap.** `checkNow()` is refused while a pre-install revalidation is
     outstanding, so its answer cannot be applied to the wrong request.
2. **Download** — the signed manifest and its detached signature are fetched
   *first* and verified with Ed25519 over their exact downloaded bytes
   (`src/security/ReleaseManifest.cpp`). The manifest's own `keyId` never
   selects a key: GameHQ tries the keys compiled into the binary, and only
   after a signature verifies does it parse the JSON and confirm the manifest
   names the same key. Product, schema, version, release sequence, key
   activation window, rollback and same-sequence equivocation are all enforced,
   and the accepted sequence is stored atomically in the user data root
   (`release-trust-state.json`), outside the replaceable program files.
   Only then is the archive the manifest authorises streamed to a `.partial`
   file, published atomically, and accepted solely when its length and SHA-256
   equal the signed artifact record. Downloads accept HTTPS only (including
   redirects), enforce a 2 GiB package ceiling, and remove incomplete files on
   cancellation or the next startup. The sibling `.sha256` asset is a human
   convenience for manual verification and is never a trust root: replacing the
   archive and the checksum together no longer produces an installable update.
   A package downloaded earlier must be hashed again and its release
   revalidated immediately before installation. See Stage 2 below.
3. **Quiescence** — the app confirms no game is currently being recorded and
   no export is finalizing before entering maintenance mode. See Stage 3.
4. **Handoff** — the app writes a schema 2 transaction file identifying itself
   by `callerPid` *and* `callerCreationTime`, plus the manifest path, manifest
   hash, signature, key id, release sequence and authorised artifact
   name/size/hash. A process id alone is not an identity: Windows reuses ids,
   so an id-only wait can return instantly for an unrelated process while
   GameHQ is still running and holding files. For each launch the app creates
   fresh READY, COMMIT and CANCEL events and passes their random attempt ID to
   `GameHQUpdater.exe --apply <transaction.json> <attempt-id>`. The helper
   validates the transaction, opens the exact caller and opens the existing
   events before signalling READY. The app waits up to 15 seconds for READY
   on its file worker, so its window keeps responding.
   On success it signals COMMIT and exits. On failure it cancels maintenance
   and stays running. A helper that starts late, observes CANCEL or loses its
   caller before COMMIT exits without installing. A retry gets fresh events.
   The app owns the maintenance marker until COMMIT transfers it to the helper.
5. **Swap** — the helper independently re-verifies the signed manifest on disk
   before it touches the archive (`updater::verifyReleaseAuthorisation`): the
   signature must still verify with a compiled key, the manifest and signature
   must match the transaction, and the manifest must authorise exactly this
   version, artifact name, size and hash. A helper older than the signed
   manifest's `minimumUpdaterVersion` refuses before it signals READY, so the
   app reports the rejection and keeps running. It then waits on the retained handle
   for that exact process. After COMMIT it requires an observed process exit
   within 60 seconds before changing the installation. It
   then extracts and
   validates the package in staging, backs up the current program-owned files,
   installs the new ones, and restarts the app in post-update validation mode.
6. **Health check** — the new process must reach a running, initialized state
   within a bounded window and write a success token; otherwise the helper
   restores the backup and restarts the previous version.
7. **Post-update greeting** — once the desktop window is visible, a short
   success toast confirms the new version; the About / What's New modal is
   never opened on its own, and the sidebar About row keeps its unread dot until
   the user opens it. Current-version notes come from
   the integrity-checked locale bundle indexed under
   `assets/release-notes/generated/`, work offline, and are marked read through
   `internal.ui.whats_new_seen_version` when the modal closes. The modal is never
   created in the game overlay. The effective application locale selects the
   complete bundle and a missing or invalid localized bundle falls back wholly
   to verified `en-US`; fields are never mixed. For a suggested version absent
   from that bundle, the dialog renders the GitHub release body's notes immediately
   and fetches `assets/release-notes/publication/<version>/release-notes.<locale>.md`
   from the exact release tag on `raw.githubusercontent.com`. A missing translation
   falls back to the English publication or discovery body. Published fallback
   documents explicitly identify their English content. Language changes fetch
   the new locale and generation checks discard stale replies.

   Remote notes are presentation-only untrusted content: the existing Markdown
   parser emits plain structured blocks and QML escapes styled text. Requests use
   HTTPS without redirects, a ten-second timeout and a 128 KiB limit; downloaded
   documents must identify the requested version. Version/tag/locale-specific
   notes, the discovery body, and a bounded offerable-release snapshot are cached atomically under
   `gamehq-data/release-notes-cache/`. A failed refresh preserves available notes;
   if neither published notes, discovery text nor cached content exists, the
   dialog offers an in-app retry. A controller-accessible GitHub link beneath
   the suggested version's notes opens that exact release page. An uncached
   offline release cannot supply text. Startup restores the snapshot after applying
   the skipped-version preference, so known updates remain visible offline. The
   first refresh is unconditional to avoid mismatched cached ETags. Confirmed
   withdrawal or an up-to-date result invalidates the persisted offer.
   Existing publication generation provides the remote documents; retain them
   in the release tag before publishing. No additional release assets are needed.

   Signed manifest and artifact evidence remain the sole inputs to download and
   installation authorization; fetched notes never authorize installation.


## Implementation stages

The helper (`src/updater/UpdaterMain.cpp`) is a small static Win32 program
with no Qt dependency, to avoid depending on DLLs the update itself might be
replacing and to keep its attack surface minimal. The work is built and
verified in nine stages; each stage must be independently testable before the
next is attempted. Stages 1, 3 and 4 are app-side preconditions, stages 2 and
5-8 run in the helper, and stage 9 covers both. This list is the authoritative
description of the flow and supersedes any earlier overview that describes a
different stage count or a temp-located helper.

1. **Transaction and dry-run** — the app writes a transaction file describing
   the pending update (target version, package path, expected checksum,
   restart command, success-token path) before launching the helper. A
   dry-run mode validates the transaction and staging plan without touching
   any file, used for automated testing. Transaction schema 1 additionally
   records `productId`, package root, staging and backup directories, and the
   durable phase marker (`download_verified` at handoff), and the writing
   process id (`callerPid`) the helper must wait out before mutating files.
   Every path is canonicalized and must remain below the package root,
   compared component by component (another drive or share never counts as
   inside). `dataDir` must be a GameHQ data location: below the package root
   (portable) or below the user's AppData (installed), never covering the
   program files or `.update`. A target version older than the helper's own
   (the installed release) is refused. The helper uses a per-transaction Windows mutex to reject a competing updater,
   then prints the full verify/extract/backup/install/restart operation list
   in dry-run mode without creating staging, backup or lock files. Outside
   dry-run every helper outcome is also appended with a timestamp to
   `.update/updater.log` (see Diagnostics), which survives the post-update
   artifact cleanup.
2. **Staging extraction and validation** — the helper extracts the update zip
   into a staging directory on the same volume as the install (never a
   different drive, so the final move can be atomic where possible).
   Extraction is hardened against zip-slip: absolute paths, drive-letter
   paths, `..` traversal, entries that escape the staging root after
   canonicalization, reserved Windows names (`CON`, `NUL`, `COM1`, ...) and
   names ending in a dot or space, and symlinks/reparse points are all
   rejected. The package is opened once with writers denied; the SHA-256
   check and every ZIP read use that same handle. Total
   uncompressed size and file count are capped. `portable.flag`, if present
   in the archive, is stripped from staging before anything else runs.
3. **Quiescence barrier** — the app only starts the handoff once no game is
   actively being recorded and no replay export is finalizing. The app
   broadcasts an `app.maintenance` message (see
   [integration-protocol.md](integration-protocol.md)) over the local pipe
   so connected clients — currently the Playnite plugin — suspend
   auto-launch and reconnect attempts until the update marker clears or a
   bounded retry window passes. An update-related pipe disconnect must never
   be treated as a crash to relaunch from.

   After the transaction is durable, the app atomically publishes
   `.update/maintenance.lock` before launching the helper. The root launcher
   and direct app entry suppress ordinary relaunches while that marker is
   active; the helper clears it only after a durable `healthy` or
   `rolled_back` phase. A missing helper plus a marker older than five minutes
   enters stale recovery, so a crash can never lock the user out permanently.
   A marker dated more than five minutes *ahead* of the clock is stale too:
   the clock was moved back after the hand-off, so the marker's age can no
   longer be measured and must not block starts until the clock catches up.
   A smaller skew stays active and expires within ten minutes of real time.
   Stale recovery never skips work: a running helper always wins, and an
   recoverable transaction goes directly to the installed static
   `GameHQUpdater --recover` before the launcher loads `app/` or promotes a
   pending helper. Missing or unreadable recovery evidence stops the launch.

   `packaging/GameHQ.iss` mirrors that same contract in `MaintenanceState`, and
   both `PrepareToInstall` and `InitializeUninstall` use it. Uninstall
   previously checked only the application mutex, so it could delete an
   installation out from under a running update; Setup treated the marker's
   mere existence as "active", so a marker left by a crash blocked it forever.
   Neither ever removes the marker or `transaction.phase` — that is the
   evidence GameHQ's own recovery needs. Both also refuse when the installed
   `app\GameHQ.exe` or `GameHQUpdater.exe` cannot be opened exclusively, which
   catches a copy running in another Windows session that the per-session
   `Local\` mutexes cannot see.

   Entering this barrier immediately blocks new screenshots and replay saves,
   stops replay auto-arming, and waits for any PNG write or clip remux already
   in flight. The wait is bounded to 30 seconds. A timeout cancels the update,
   re-enables capture, and never cancels or kills the user's export. Only after
   both capture services report ready is configuration flushed and the update
   state allowed to advance to `Quiescent`.
4. **Pre-update data snapshot** — before the swap, the app records enough
   metadata (file counts, sizes, or hashes of `Captures/` and
   `gamehq-data/`) to let post-update tests prove those directories are
   byte-identical afterward. The snapshot is written next to the transaction
   file so the helper can hand it to the post-update validation run.

   After the old process closes SQLite, the helper snapshots only
   `config.json`, `gamehq.db`, and the database `-journal`/`-wal`/`-shm`
   sidecars. A manifest records which files originally existed; a sidecar it
   does not name is moved aside on restore, because SQLite would play a journal
   left by the failed version back into the restored database. Restore first prepares all
   snapshot copies, preserves the failed version's current state, then
   publishes the old set together; any restore error puts the pre-restore set
   back. `Captures/` is never enumerated, copied, removed or restored.
5. **Program-file swap** — the helper moves only the program-owned allowlist
   into a backup directory, then installs the new files from staging into
   their place. File moves retry with bounded backoff, since antivirus
   scanners and Explorer can briefly lock freshly written files on Windows.
   Retries use 100/250/500/1000/1500/2000 ms delays and only apply to sharing,
   lock, or bounded access-denied errors. A permanent error immediately moves
   already-installed files back to staging and restores the previous files in
   reverse order. If that restoration is itself blocked, the backup is retained
   for interrupted-update recovery and is never deleted as though rollback won.
6. **Healthy-start handshake** — the helper restarts the root launcher with
   a post-update validation flag. The new process performs its normal
   `App::init()` sequence (database, migrations, QML engine, services, event
   loop), stays alive 5-10 seconds inside the running event loop, and only
   then writes its success token. The helper waits up to two minutes for
   that token so a slow first start (antivirus scanning the new binaries,
   migrations, a cold disk) is not mistaken for a failure, but stops waiting
   at once if the whole new process tree has already exited. Once the token
   is seen the update is never rolled back: if the helper then fails to record
   the `healthy` phase, recovery accepts the matching token instead. The backup and pre-update snapshot are retained until the *next* successful
   start or until the user starts downloading another update, not deleted at
   the first token, in case the freshly started version later crashes.
7. **Rollback and interrupted recovery** — if the health token is not seen in
   time, the helper restores the backup verbatim and restarts the previous
   version. On next launch, the app also detects and cleans up any stale
   staging or transaction left behind by a helper that never completed
   (crash, forced shutdown, power loss).
   An atomic phase marker and pre-swap journal record which allowlisted old
   and new paths existed. Recovery can therefore restore a mixed mid-swap
   state without guessing; program and data rollback form one outcome, and
   the previous launcher runs only after both have succeeded.
8. **Helper self-update** — a newer package may ship a newer
   `GameHQUpdater.exe`. The new helper stages as
   `GameHQUpdater.pending.exe` and is promoted to `GameHQUpdater.exe` only
   after the swap that shipped it completes successfully, so a bad helper
   build can never strand the updater. Both the signed release manifest and
   `update-package.json` carry a `minimumUpdaterVersion` (release tooling
   writes the same value from `packaging/minimum-updater-version.txt`). If the
   installed helper is older than either, it refuses to stage or install and
   the user is told to use the manual download; the signed value is checked
   before the hand-off, the package value after extraction.
   The helper exposes a no-write `--self-test`; the launcher promotes a pending
   helper only when the global updater activity mutex is absent and that test
   exits successfully. A pending executable that runs and fails or hangs in
   its self-test, or that Windows reports as not a runnable image, is discarded
   while the existing helper remains untouched. Any other launch failure (a
   scanner or another reader holding the file, low resources) keeps the
   pending helper for the next launch, because the package that shipped it
   will not deliver it again.
9. **Failure-injection suite** — an automated test matrix exercises every
   failure path deliberately: corrupted zip, checksum mismatch, interrupted
   download, read-only target, insufficient disk space, disconnected
   network, a failed file swap, and a new version that never reaches the
   health token. Every case must end with the previous version intact and
   running, and with `Captures/`/`gamehq-data/`/`portable.flag` unchanged.

### Helper modes and who may run them

The helper runs as the same user as GameHQ and never elevates, so none of
these checks is a privilege boundary: a same-user process can already rewrite
the program folder. They exist so that a late, duplicated or accidental helper
run cannot damage a live installation. Every mode first takes the global
`Local\GameHQUpdaterActive` mutex and a per-transaction mutex. `--dry-run`,
`--stage` and `--apply` re-verify the transaction, the package and its signed
manifest (`loadAndValidateTransaction`). `--recover` and `--confirm-health`
validate only the product, version and paths (`loadTransactionForRestore`), so
an update interrupted before its download was lost can still be undone.

| Mode | Mutates | Guard |
| --- | --- | --- |
| `--dry-run` | nothing (no log either) | none needed |
| `--stage` | creates `.update/staging` only | schema 2, signed minimum helper version, hash-pinned package, ZIP validation; refuses an existing staging directory; live files untouched |
| `--apply` | program files, data snapshot | schema 2, signed minimum, exact caller (pid + creation time), per-attempt READY/COMMIT handshake, observed caller exit; then a fresh extract and validation, snapshot, journalled swap and health check |
| `--recover`, `--confirm-health` | restores or confirms an interrupted `--apply` | driven only by the phase marker, swap journal, snapshot and health token on disk; installs nothing new, so schema 1 transactions remain accepted |

The swap moves the staged files without hashing them again. Under `--apply`
they were extracted from the hash-pinned package moments earlier by the same
helper run, and anything able to alter staging in that window could equally
alter the installed files afterwards. The former single-step modes
`--snapshot-data`, `--restore-data`, `--swap` and `--wait-health` had no
production caller and skipped the caller proof, the phase marker and staged
content validation; the helper now rejects them as unknown modes (exit 1).

## Diagnostics

The helper (`GameHQUpdater.exe`) appends timestamped outcomes to its own
persistent log at `.update/updater.log` (next to the transaction file),
independent of the application process, which may not be running for parts
of the swap. Dry-run never opens it. GameHQ's cleanup of completed update
artifacts deliberately keeps `updater.log`; the application's own log
(`gamehq-data/logs/gamehq.log`) is a separate file and does not include it.

## Authenticity

Trust comes from a signed release manifest, not from GitHub or the checksum
file (`src/security/`, shared by the app and the static helper; design notes
in [release-manifest-security-review.md](release-manifest-security-review.md)):

- **Signature.** Each release publishes `gamehq-release.json` and a detached
  `gamehq-release.sig`. The signature is Ed25519 (Monocypher) over the exact
  downloaded manifest bytes; JSON is parsed only after it verifies.
- **Compiled keys.** The trusted public key comes from
  `packaging/release-trust.json` (public material only) and is compiled into
  both `GameHQ.exe` and `GameHQUpdater.exe`. A manifest can never add, promote
  or restore a key, and its `keyId` must name the key that actually verified.
  The RFC 8032 test key is compiled into the shipped table only through the
  `GAMEHQ_RELEASE_TRUST_TEST_KEYS` escape hatch (default OFF);
  `GameHQUpdater.exe --release-trust-self-test` reports the table as
  `production` or `test-only`.
- **Anti-rollback.** Each key has a minimum release sequence. The highest
  accepted `releaseSequence` and the manifest's SHA-256 are stored atomically in
  `release-trust-state.json` in the user data root. A lower sequence is
  rejected as rollback; the same sequence with different manifest bytes is
  rejected as equivocation.
- **Artifact binding.** The manifest must name this product, schema, version
  and update zip; the downloaded zip is accepted only when its size and
  SHA-256 equal the signed artifact record, and the helper re-verifies the
  manifest before touching the archive (see Download and Swap above).
- **Checksum file.** The `.sha256` asset beside the zip is only for manual
  verification ([Download Verification](download-verification.md)); it is
  never a trust root.
- **Betas.** Beta pre-releases are verified with the same production key and
  the same rules; there is no weaker beta trust path.
- **Publisher identity.** Authenticode is a separate layer. Release
  validation (`packaging/validate-release.ps1`) has `unsigned-beta`,
  `unsigned-stable` and `signed` trust modes; `unsigned-stable` requires the
  production Ed25519 manifest, and a `-betaN` tag requires `unsigned-beta`.
  [Download Verification](download-verification.md) states the current
  signing status.

## Completed-update startup and recovery

Starting with 0.8.1, terminal `healthy` and `rolled_back` phases take precedence
over a retained `swap.manifest`. The application starts normally, still checks
active maintenance, and retains rollback material until a subsequent successful
start has run for seven seconds. Starting a new download in the same session
does the same cleanup first, because the helper installs only over a cleared
transaction; an update that still needs recovery is left alone and refuses the
download. Cleanup stops at the first failure and removes
`transaction.phase` last. A locked file therefore leaves a completed state that
can start again and retry cleanup; `updater.log` remains for diagnostics.
An interrupted swap with a readable journal goes through recovery even if its
phase is missing. An unreadable or unknown phase, an orphan snapshot, or a
backup without a journal stops startup and preserves the files for repair.
During validation, missing rollback files allow only `--confirm-health`.
The helper validates the transaction paths and accepts a matching health token before
restarting. A missing or mismatched token leaves the installation untouched.
Rollback retains its journal and snapshot until the terminal phase is durable.

For an affected 0.8.0 installation that cannot open, use the fixed installer
over the existing installation once the hotfix is published. Do not uninstall
or remove the profile, library database, favorites or captures. The narrowly
guarded `packaging/repair-completed-update.ps1` is an alternative local recovery:
it requires `healthy`, idle processes/mutexes and program hashes matching the
retained completed 0.8.0 package. It copies diagnostic evidence and renames only
the stale journal, keeping the change reversible. It refuses incomplete updates.

`packaging/test-update-lifecycle.py` exercises the actual signed full-payload
transaction using the test-trust helper twin, real application post-update
initialization, orderly shutdown and two ordinary launches. Its disposable
profile includes settings, a library game, a favorite capture and capture bytes;
all are compared after the update and each restart. Test trust is not release
signing or publication approval.
The desktop-safe transaction tests and full lifecycle input check have
separate instructions. [Regression and release evidence](testing/regression-evidence.md)

## Unsupported locations

Self-update is only offered when the package root is locally writable and
the staging/backup directories fit on the same volume. In every other case
GameHQ falls back to pointing the user at a manual download instead of
attempting an unreliable in-place swap:

- Program Files or another location without write rights for the current user
- UNC paths or network shares
- Removable media (USB) or exFAT/FAT32 volumes
- Paths long enough to risk Windows path-length limits
- A staging location forced onto a different volume than the install

No elevation or UAC prompt is used to work around any of these in v1.
