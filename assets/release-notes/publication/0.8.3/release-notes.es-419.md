# GameHQ 0.8.3 (2026-12-16)

> This document is the original **English (en-US)** release note. No reviewed Spanish (Latin America) translation exists for this version, so the complete English text is published unchanged.

## Replay storage

- GameHQ removes temporary footage when its game window closes. The two most recent replay buffers can survive switching windows. A replay already being saved keeps the footage it needs until the export finishes.
- The first launch after updating removes leftover replay segments from earlier runs and checks periodically for abandoned files. Saved screenshots and clips are preserved.
- Replay recording pauses with a notification when disk space is critically low and resumes automatically when enough space is available.
