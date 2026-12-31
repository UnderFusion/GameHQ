# Versioning & Documentation Rules

> **Beta status (2026-12-31)** — [0.8.4 Beta 1](releases/0.8.4-beta1.md) is the current pre-release (`v0.8.4-beta1`, `GAMEHQ_PRERELEASE=beta1`, sequence **56**, `Latest=false`). It adds the window styles; 0.8.3 stays Latest Stable. The next published build needs sequence 57 or higher.

> **Release status (2026-12-29)** — [0.8.3](releases/0.8.3.md) is the latest stable release (`v0.8.3`, empty `GAMEHQ_PRERELEASE`, sequence **55**). It promotes [Beta 3](releases/0.8.3-beta3.md) (sequence 54) without application code changes and combines the notes of Betas 1-3. The owner waived the remaining eight-hour recording checks, so the notes list long sessions as unconfirmed. See the [release history](README.md) and [changelog](../CHANGELOG.md). The owner policies below describe earlier releases.

> **Owner policy (2026-10-30, 0.8.2 Beta 1):** Preserve the accepted native Share/Guide and update-dialog changes, build and verify the full application, and publish **GameHQ 0.8.2 Beta 1** with production Ed25519 release sequence **40**. Set `VERSION=0.8.2`, compile `GAMEHQ_PRERELEASE=beta1`, use `v0.8.2-beta1`, and mark it as a pre-release with `Latest=false`. Keep **0.8.1 as Latest Stable** and preserve existing releases and tags. After verification, ask the issue #32 reporter to test native Share without the DS4Windows keyboard macro. Keep the issue open; 0.8.2 Stable requires hardware confirmation and a later owner publication decision.

> **Owner policy (2026-10-29, Stable):** Urgently publish **GameHQ 0.8.1 Stable** as Latest with both validated Beta 1 fixes. Keep `VERSION=0.8.1`, clear `GAMEHQ_PRERELEASE`, use tag `v0.8.1`, production Ed25519 signing and release sequence **39**. Run focused regression and installation checks, including an actual 0.8.0 update, repeated ordinary starts and installer repair with user data preserved. Preserve the existing 0.8.0 and Beta 1 releases and tags. Real DS4Windows hardware confirmation remains pending; keep issue #32 open without delaying stable. Affected users must manually install 0.8.1 over the existing installation without uninstalling or deleting data. This supersedes the earlier prohibition on stable publication.

> **Owner policy (2026-10-29, Beta 1):** Publish **GameHQ 0.8.1 Beta 1** with both validated hotfixes before stable. Keep `VERSION=0.8.1`, compile with `GAMEHQ_PRERELEASE=beta1`, use tag `v0.8.1-beta1`, production Ed25519 signing and release sequence **38**, and mark the release as a pre-release with `Latest=false`. Rebuild genuine beta packages. Keep **0.8.0 as Latest Stable** and preserve its tag, assets and release history. Real DualSense + DS4Windows + HidHide confirmation remains pending. Later betas and stable each require a fresh sequence; stable publication is not authorized.

> **Owner policy (2026-10-26, update-detection rebuild):** The first stable 0.8.0 publication (sequence 36, commit 456f2d5) was withdrawn because 0.7.9-style 24-hour gating hid it from running installs. 0.8.0 is republished from the fixed commit with release sequence 37 and the `v0.8.0` tag moved to that commit by the owner; the version stays 0.8.0 by owner decision.
>
> **Earlier owner policy (2026-10-26):** Betas 1-4 of 0.8.0 are published. Stable 0.8.0 is prepared as a release candidate (`v0.8.0`, release sequence 36, `unsigned-stable` trust with the production manifest) and is published only after the owner approves it. Its release notes collect every change since stable 0.7.9 and open with the Special Thanks to @galcn10.
>
> **Earlier owner policy (2026-10-19):** 0.7.9 remains the published stable release. The next development line is **0.8.0**, starting with `v0.8.0-beta1` for the silent-clip audio repair. Its release notes collect changes since stable 0.7.9, including the 0.7.10 betas, with the reporter thank-you reserved for stable 0.8.0. Stable 0.8.0 is a later release decision; preparing Beta 1 does not promote it to stable.
>
> **Earlier owner policy (2026-10-08):** 0.7.10 shipped first as `v0.7.10-beta1` (Xbox mode with Playnite, notifications kept out of screenshots), then `v0.7.10-beta2` (controller shortcuts in non-Steam games). Betas of one version share its in-app release notes, but every published build requires a fresh release sequence.
>
> **Earlier owner policy (2026-09-25):** 0.7.8 is published. The Bluetooth DualSense hotfix is **0.7.9**, shipped first as the `v0.7.9-beta1` GitHub pre-release. `VERSION` stays plain `MAJOR.MINOR.PATCH` (the updater and release-note schema reject suffixes); a beta is identified by its tag and release title only. Internal implementation slices do not increment the product version.

## Scheme

GameHQ uses Semantic Versioning as plain `MAJOR.MINOR.PATCH`.

- `MAJOR` - `1.0` is the first polished release; later major bumps are for breaking data/config format changes.
- `MINOR` - active development line or roadmap milestone family.
- `PATCH` - advances for an owner-designated product release, not each internal change.

Current development line: `0.8.x`.

On 2026-09-22, `git ls-remote --tags origin 'v0.7.*'` and `gh release list`
confirmed v0.7.7 as the latest published GameHQ version (2026-09-07).
The 0.7.8-0.7.43 development slice labels had no published tags/releases.
Their changes are consolidated into the 0.7.8 local candidate. All 80 published
release-note source documents for 0.7.3-0.7.7 were verified byte-for-byte against
tag v0.7.7; no public history was rewritten. Git commits remain historical
implementation checkpoints, and package source-input hashes distinguish local
uncommitted candidates sharing the same product version.

Patch numbers run from `0` to `99` within a minor line. After `0.5.99`, the next version is `0.6.0`. The first version after the old `0.1.0-dev.N` scheme is `0.5.0`; the next changed build is `0.5.1`.

The single source of truth is the `VERSION` file in the repo root. CMake reads it and injects `GAMEHQ_VERSION` into the binary; the About/sidebar version label and logs display it. `VERSION` is registered as a CMake configure dependency, so incremental builds reconfigure when the file changes.

The matching release-note source must be prepared in
`assets/release-notes/versions/<version>/` and registered newest-first in its
manifest. Preserve released history and use explicit whole-English fallback
documents for locales whose new notes are not translated. Run
`python tools/i18n/generate_release_notes.py` and
`python tools/i18n/generate_release_publication.py` before configuring: CMake
requires the generated offline index to match `VERSION`. Generated bundles,
indexes and publication artifacts must never be edited by hand. Preparing these
local files does not publish or tag a release.

## Release Checklist

1. Use the owner-designated release version in `VERSION`; never add a `-betaN` suffix to it. A beta is packaged with `-GitTag v<VERSION>-betaN -TrustMode unsigned-beta`; the source offer and release validation accept that tag form only with beta trust.
   The build must be configured with `-DGAMEHQ_PRERELEASE=betaN` (empty for a stable tag); `validate-release.ps1` refuses a mismatch, because the in-app beta channel ranks installs by that suffix.
   Every published build, beta or stable, needs a new `packaging/release-sequence.txt` value. Betas of one version used to share a sequence (Beta 1 and Beta 2 of 0.7.10 both used 34); the updater rejects a reused sequence with different manifest bytes, so in-app beta-to-beta updates require a fresh one.
2. Add a `CHANGELOG.md` entry with Added/Changed/Fixed/Removed sections as needed.
3. Update affected docs in `docs/` when code changes behavior, architecture, storage, setup, capture, overlay, input, or UI rules.
4. Update `docs/README.md` if a doc is added, renamed, or its purpose changes.
5. Update the roadmap or subsystem documentation when scope or behavior changes.
6. Database schema change? Add a migration and bump `PRAGMA user_version`; see [database.md](database.md).

## Changelog Format

[Keep a Changelog](https://keepachangelog.com/): one `## [x.y.z] - YYYY-MM-DD` section per version, newest on top.
