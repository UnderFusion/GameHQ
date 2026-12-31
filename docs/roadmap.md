# Roadmap

This document describes product direction. Shipped behavior is documented in
the changelog and current subsystem documentation.

## 0.1 — Native Gallery MVP
Prove the gallery beats Xbox Game Bar. Portable C++/Qt app, SQLite, folder scan, large preview, thumbnails, favorites, grouping, basic controller nav, tray, settings.
**Accept:** portable launch · user picks folder · images+videos in gallery · keyboard/controller browsing · favorites persist across restart · thumbnails cached · tray works.

## 0.2 — Overlay Shell MVP
Core in-game overlay before capture features. Separate frameless topmost window, hotkey + controller toggle, appears above borderless game, Circle/back closes, focus returns to game, nav + open/close sounds.
**Accept:** opens above borderless-fullscreen game · closes with PS/Circle · never opens desktop window · controller nav works · game ignores controller while overlay focused · focus restored · sounds play.

## 0.3 — Input System
DualSense detection, Share tap/hold, PS detection (best effort), global hotkeys, bindings model, binding test screen, tap-vs-hold, overlay routing.
**Accept:** tap and hold trigger distinct test actions · tap never fires after hold · hotkeys global · bindings persist · PS optional · overlay consumes input.

## 0.4 — Screenshot Capture
WGC screenshot, game detection, PNG to per-game folder, DB, thumbnail, sound, notification, only-in-games gate.
**Accept:** Share tap + hotkey both save · correct game folder · appears in gallery immediately · metadata in SQLite · sound plays · blocked outside games.

## 0.5 — Replay Buffer MVP
1080p30 H.264, 5-min buffer of 10-s segments, WASAPI audio, Share-hold export, MP4, gallery, sound, notification.
**Accept:** buffer runs while gaming · segments rotate & old ones deleted · hold exports last 5 min · clip plays with audio · in gallery · no stray screenshot.

## 0.6 — Controller-Friendly Overlay Gallery
Console-feel gallery: big preview, thumb strip, full pad mapping (X/Circle/Triangle/Square/L1/R1/Options), nav + feedback sounds.
**Accept:** fully mouse-free · browse/play/favorite/delete from pad · couch-readable · sounds subtle.

## 0.6.x — Distribution & Integration Foundation
About page with version/links, safe self-update with backup and rollback, a
private local IPC channel, and a companion Playnite plugin that reports game
identity without weakening GameHQ's own detection authority. Design in
[updater.md](updater.md) and [integration-protocol.md](integration-protocol.md).
**Accept:** users see their version and can check for/apply updates without
losing recordings, settings, or their portable/installed choice · a failed
update always rolls back · Playnite users get faster, more reliable game
detection · GameHQ keeps working fully standalone without Playnite.

## 0.7.x and 0.8.x — shipped lines (history)
The version numbers moved past this roadmap's original 0.7 milestone, which
did not ship (below). This list is shipped history only; which version is
current is stated in one place, [versioning.md](versioning.md). Shipped work is
recorded in `CHANGELOG.md`; highlights:

- **0.7.x** (0.7.0-0.7.9 stable): sixteen UI languages (0.7.7); Share to
  Telegram Desktop, Discord and other destinations, reliable DualSense over
  USB and Bluetooth, overlay options and full-screen viewer, and a gallery
  that follows Explorer changes (0.7.9).
- **0.8.0** (includes the 0.7.10 betas): game-only audio source, reported
  audio failures instead of silent clips, A/V sync across stalls, dependable
  HDR screenshots, Recycle Bin deletes that keep imported originals, improved
  update detection and an opt-in beta update channel.
- **0.8.1**: startup and controller hotfixes.
- **0.8.2** (Betas 1-11, then Stable): native Share/Guide routing,
  update-dialog feedback, community capture/controller/Playnite fixes. Notes:
  [releases/0.8.2.md](releases/0.8.2.md).
- **0.8.3** (Betas 1-3, then Stable): replay storage limits and low-disk
  protection, recording diagnostics and presets, clip recovery, encoder and
  memory fixes, faster libraries, controller and accessibility work. Notes:
  [releases/0.8.3.md](releases/0.8.3.md).
- **0.8.4** (Beta 1): GameHQ's own window frame in four styles. Notes:
  [releases/0.8.4-beta1.md](releases/0.8.4-beta1.md).

## Storage & Cleanup (planned; originally 0.7, not shipped)
GameHQ still has no quota or automatic capture cleanup ([storage.md](storage.md#cleanup)).
Limits, auto-cleanup, favorite protection, disk warnings, manual cleanup screen, per-game usage.
**Accept:** limit respected, oldest non-favorites deleted, favorites untouchable, per-game view, imports never modified without opt-in.

## 1.0 — Polished Release
Quality presets, per-game profiles, external imports (Game Bar/Steam/NVIDIA/OBS), advanced settings, reliable tray, autostart, portable mode, sound packs, custom bindings UI, notifications, crash-safe logging, settings export/import, themes.
