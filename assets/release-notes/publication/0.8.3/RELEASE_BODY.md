# GameHQ 0.8.3 (2026-12-29)

## Replay storage

- Temporary replay footage no longer piles up until the drive is full. GameHQ removes it when the game window closes and keeps at most the two most recent buffers, so switching between windows can preserve footage. A replay that is still being saved keeps the footage it needs.
- The first launch after updating removes leftover replay segments from earlier runs, and GameHQ keeps checking for abandoned ones. Saved screenshots and clips are preserved.
- When the replay drive has less than 512 MB free, GameHQ clears unused temporary footage first. If space is still low, recording pauses with a notification and resumes once 768 MB is free. Space checks account for your recording quality and length.

## Recording and replays

- Settings > Replay shows recording status, frame delivery, dropped frames, audio timing and estimated buffer size. You can copy the measurements without game names or file paths.
- Choose a recording preset for the most recently identified game: your global settings, 30 fps at 8 Mbps, or 60 fps at 20 Mbps.
- Restore brings back a clip that finished encoding but could not be put in place, for example because a drive was disconnected. Reconnect the drive and try again. Incomplete recordings cannot be restored.
- Repeated saves keep more of the requested history. If a segment fails, GameHQ no longer offers older footage as the latest replay.
- Recording continues through still scenes and follows a resized window even if the picture then stops changing. Windows with an odd size no longer risk a slanted picture.
- GameHQ can keep recording while a slow disk finishes the previous segment, which reduces pauses and dropped frames. It copies only the frames it needs and waits less for the graphics card.
- AMD and NVIDIA recording can reuse the hardware encoder between segments. If the encoder stops responding, GameHQ limits the wait and tries to restart it. The segment being recorded at that moment can be lost.
- On NVIDIA graphics, another program using the encoder no longer stalls recording at a segment change, and stopping a recording under heavy load no longer crashes GameHQ.
- Fixed a memory leak at segment boundaries and reduced audio drift in long recordings.
- Desktop audio follows a change of the Windows output device.

## Gallery and library

- Large libraries open without rewriting every entry. Filtering, bulk selection and folder scans do less work, and previews are created more slowly while you record.
- Mouse, keyboard and controller share one gallery selection. A click selects without the blue frame, and the next key or controller move continues from there. Hovering no longer moves the selection.
- A new capture that reuses a deleted filename appears in the gallery. Captures return when a disconnected drive comes back.
- Bulk deletion checks files in the background, and the overlay checks the original file again before deleting it.
- After backing up the library, GameHQ removes unused game entries left by browser titles and no longer adds new ones. The sidebar keeps its position when a game starts or closes.

## Controllers and shortcuts

- Disconnecting a controller no longer triggers a held button or interrupts gestures on another controller. Switching between two PlayStation controllers no longer loses, repeats or invents presses.
- GameHQ reads older joystick inputs directly to avoid a crash in a Windows component, and filters duplicate presses when Windows lists one controller several times.
- Extra controller buttons and mouse shortcuts in a preset work after setup, after a restart and when presets change.
- Resetting a shortcut keeps both slots if saving fails, and GameHQ tells you when a setting could not be saved. Existing shortcuts and presets are preserved.
- Controller diagnostics explain which DualSense layout was selected and why.

## Interface and accessibility

- Clicks in dialogs and the update banner no longer reach the settings behind them. Tab stays inside an open dialog, and focus returns when it closes.
- The overlay game list scrolls and always highlights the game being shown.
- Buttons, tiles and settings announce their name, role and state to screen readers.
- Themes display their own window backgrounds, such as the purple fade of Synthwave.
- Advanced settings show the actual folder, capture and HDR state, and Help shows your current shortcuts.
- The main window rechecks its position when the resolution or display scale changes.

## Performance and reliability

- GameHQ scans running programs far less when no game is in front, and writes to its database less while you play. The hidden overlay releases its large images.
- Saving settings and checking the library on a busy disk are less likely to freeze the window.
- Fixed a crash while capture was shutting down. GameHQ can now save a short crash report even after memory corruption.
- Interrupted updates and profile imports recover more safely, and another update can be installed right after updating.
- Portable profiles opened by recent versions can be imported, including controller presets.
- A cancelled or timed-out share no longer interferes with the next attempt. Share destinations that cannot be loaded show why and can be retried.
- GameHQ handles Playnite reconnections more reliably.

## Known limitations

- The final eight-hour recording checks on AMD and NVIDIA were stopped after about three hours of footage. They had not reported an encoder hang by then, but longer sessions remain unconfirmed.
- HDR, audible playback, the Unreal Editor preview scenario and some physical controller combinations still need confirmation in real use. One Windows capture preview test crashed once during development and passed three follow-up runs. Its cause is unknown.
- Playnite capture and game matching reports (#37, #43) remain open. If something does not work, please [open an issue](https://github.com/UnderFusion/GameHQ/issues).

## Downloads and verification

- See the [full changelog](https://github.com/UnderFusion/GameHQ/blob/v0.8.3/docs/releases/0.8.3.md#beta-1-3) for the individual Beta 1-3 changes.
- Choose Setup for an installed copy or extract Portable into its own folder. Stable updates do not require enabling beta updates.
- Windows binaries are not Authenticode-signed. Windows may show Unknown Publisher or SmartScreen warnings. The Ed25519 production release manifest and SHA-256 files verify the release.
- GameHQ core is GPL-3.0-only. The Playnite integration and public protocol remain MIT-licensed.
- [Corresponding source](https://github.com/UnderFusion/GameHQ/releases/download/v0.8.3/GameHQ-0.8.3-source.zip) and [source SHA-256](https://github.com/UnderFusion/GameHQ/releases/download/v0.8.3/GameHQ-0.8.3-source.zip.sha256). See [Download verification](https://github.com/UnderFusion/GameHQ/blob/v0.8.3/docs/download-verification.md) and the [Code signing policy](https://github.com/UnderFusion/GameHQ/blob/v0.8.3/docs/code-signing-policy.md).

<!-- gamehq:locale-index -->

## Release notes in other languages

These release notes are published in English by default. [Release notes in 16 languages](https://github.com/underfusion/GameHQ/tree/v0.8.3/assets/release-notes/publication/0.8.3) are kept in the repository; they are not attached to this release as separate downloads.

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
