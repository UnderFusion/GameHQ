# diagnostics

## Main units
- `Logger` — routes Qt logging to `<data>/logs/gamehq.log`; synchronous,
  flushed per line, rotates at 8 MiB.
- `CrashDump` — local minidumps on unhandled exceptions and `std::terminate`.

## Threading
Callable from any thread (the logger serializes writes with a lock). The crash
writer thread is started at install time.

## Dependencies
None inside `src/`.

Docs: [threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md#7-errors-and-logging).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
