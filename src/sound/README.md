# sound

## Main classes
- `SoundEngine` — pre-loads embedded WAV effects (`qrc:/sounds/`) and plays
  them; reads `sounds.enabled` live.
- `SoundLevels` — which volume an event uses, slider → amplitude.
- `SoundLoadTracker` — load-status bookkeeping, free of Qt Multimedia.

## Threading
GUI thread.

## Dependencies
`config/`.

Docs: [sound-system.md](../../docs/sound-system.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
