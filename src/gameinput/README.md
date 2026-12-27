# gameinput

Microsoft GameInput provider, behind a seam so it is testable and optional.

## Main classes
- `IGameInputApi` — the seam; `ProductionGameInputApi` (explicit
  `LoadLibrary`) and `FakeGameInputApi` (tests).
- `GameInputWrapper` — session lifetime and callback registration.
- `GameInputEvent`, `GameInputEventQueue`, `GameInputQtDispatcher` —
  immutable events, bounded MPSC queue, the only bridge to Qt.
- `GameInputFocusPolicy`, `GameInputFocusController` — background vs
  exclusive-foreground policy; the controller is its single owner.
- `NeutralHandoff`, `NeutralHandoffRunner`, `IsolationCapability` — release
  of the exclusive policy and what isolation may be claimed.
- `StandardControlMap`, `GameInputLabelMap.h` — flags → canonical control ids.
- `GameInputRuntimeProbe.cpp` — separate probe executable.

## Threading
GameInput callbacks run on runtime threads and only push values into the
queue. `GameInputQtDispatcher` drains it on its own `std::thread` and delivers
on the GUI thread (queued).

## Dependencies
The provider uses the shared input value and observability units, not the
input runtime. The input-owned `GameInputRouter` consumes the event queue.
Vendored headers live in `third_party/gameinput/`.

Docs: [controller-input.md](../../docs/controller-input.md), [extending.md](../../docs/extending.md#add-a-controller-backend).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
