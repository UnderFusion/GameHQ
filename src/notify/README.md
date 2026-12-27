# notify

## Main classes
- `NotificationCenter` — lazy, frameless, topmost, click-through,
  non-activating toast window, excluded from capture.
- `ToastModel` — visible presentation only.

## Threading
GUI thread.

## Dependencies
None inside `src/` (`App` connects capture outcomes to it).

Docs: [notifications.md](../../docs/notifications.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
