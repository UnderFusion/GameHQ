# GameHQ 0.8.2 (2026-12-10)

## Screenshots and replays

- Optional background capture keeps recording the last active game when you switch apps. Pin a game or return to automatic capture from the tray.
- Windowed capture sticks to the game's content and leaves out its title bar, the taskbar, and overlapping windows. Moving a window keeps recording. Resizing re-arms capture once. (#40)
- Always mode captures still windows and more maximized windows. The desktop and taskbar remain screenshot targets, and clicking the taskbar no longer displaces the replay of the window you were using. (#37)
- Choose independently whether screenshots and replays show the Windows pointer on supported Windows versions. Screenshots default to off and replays to on. Game-drawn crosshairs are unchanged. (#41)
- Replay recording reuses the hardware encoder where supported and can fall back if reuse fails. Export recovers audio and video samples that could be missed at segment ends. (#39)

## Library, tray and windows

- Clear imports from unwatched folders without deleting original media. Opt-in automatic cleanup keeps favorites. Manual cleanup previews the changes and includes favorites only if you ask it to. Re-add the folder to import the media again. (#45)
- Choose screenshot and replay destinations in Settings > Library > Managed locations, and a log folder in Settings > Advanced > Locations. Changing a destination does not move earlier captures.
- The tray names the current capture target and distinguishes screenshots, replays and problems. Saved screenshots show a light-blue camera and saved replays a yellow dot. (#37, #38)
- Game icons stay properly sized on scaled displays. The tray menu and main window recover more reliably when monitors sleep, reconnect or switch HDR modes. (#42)
- Large watched-folder scans, new gallery entries and thumbnail work put less load on the interface. Controller events and integration work use bounded queues.

## Controllers, shortcuts and Playnite

- Share and Guide gestures survive ordinary controller-source switches. View/Back double presses no longer also run the single-press action. Extra buttons can be bound when Windows reports them separately. (#33)
- Keyboard shortcuts can be edited, removed and saved. If another app already owns a replacement shortcut, GameHQ keeps the previous working one. (#36)
- Playnite game detection handles missing process IDs and some launcher handoffs more reliably with [GameHQ Integration 0.4.14](https://github.com/UnderFusion/GameHQ/releases/tag/playnite-v0.4.14), which is still a separate prerelease. Removing a game from the allowlist stops its capture. (#37, #43)
- Capture recovers after an overlay pauses a game. About no longer passes gallery navigation or sounds through the dialog. Tray Exit no longer waits indefinitely for capture preparation. (#34)

## Updates and recovery

- Install and restart directly from the update banner, with progress next to the controls. GameHQ notifies you after a successful update without opening About.
- Withdrawn updates clear their offer. Cancelled or failed update preparation can resume capture. The installer and updater check the helper version and recover more safely from interrupted installs.
- The Windows packages use Qt 6.11.3 and FFmpeg 7.1.5.

## Known limitations

- Playnite capture and game matching (#37, #43), the reported tray-exit case (#34), and 8BitDo behavior (#33) are still open for follow-up. Some fixes in those areas do not close the reports.
- Long AMD recordings, some physical controller configurations, and the reported intermittent recording pause remain unconfirmed. The full five-second pause was not reproduced in the bounded test.
- See the [Beta 1-11 changelog](https://github.com/UnderFusion/GameHQ/blob/v0.8.2/docs/releases/0.8.2.md#beta-1-11) for the individual changes and release links.

## Downloads and verification

- Choose Setup for an installed copy or extract Portable into its own folder. Stable updates do not require enabling beta updates.
- Windows binaries are not Authenticode-signed. Windows may show Unknown Publisher or SmartScreen warnings. The Ed25519 production release manifest and SHA-256 files verify the release.
- GameHQ core is GPL-3.0-only. The Playnite integration and public protocol remain MIT-licensed.
- [Corresponding source](https://github.com/UnderFusion/GameHQ/releases/download/v0.8.2/GameHQ-0.8.2-source.zip) and [source SHA-256](https://github.com/UnderFusion/GameHQ/releases/download/v0.8.2/GameHQ-0.8.2-source.zip.sha256). See [Download verification](https://github.com/UnderFusion/GameHQ/blob/v0.8.2/docs/download-verification.md) and the [Code signing policy](https://github.com/UnderFusion/GameHQ/blob/v0.8.2/docs/code-signing-policy.md).

<!-- gamehq:locale-index -->

## Release notes in other languages

These release notes are published in English by default. [Release notes in 16 languages](https://github.com/underfusion/GameHQ/tree/v0.8.2/assets/release-notes/publication/0.8.2) are kept in the repository; they are not attached to this release as separate downloads.

| Language | Locale | Content |
| --- | --- | --- |
| English | `en-US` | English source |
| 简体中文 | `zh-Hans` | English fallback (no reviewed translation) |
| Русский | `ru-RU` | English fallback (no reviewed translation) |
| Español | `es-ES` | English fallback (no reviewed translation) |
| Português (Brasil) | `pt-BR` | English fallback (no reviewed translation) |
| Deutsch | `de-DE` | English fallback (no reviewed translation) |
| 日本語 | `ja-JP` | English fallback (no reviewed translation) |
| Français | `fr-FR` | English fallback (no reviewed translation) |
| Polski | `pl-PL` | English fallback (no reviewed translation) |
| 한국어 | `ko-KR` | English fallback (no reviewed translation) |
| 繁體中文 | `zh-Hant` | English fallback (no reviewed translation) |
| Türkçe | `tr-TR` | English fallback (no reviewed translation) |
| ไทย | `th-TH` | English fallback (no reviewed translation) |
| Español (Latinoamérica) | `es-419` | English fallback (no reviewed translation) |
| Українська | `uk-UA` | English fallback (no reviewed translation) |
| Italiano | `it-IT` | English fallback (no reviewed translation) |
