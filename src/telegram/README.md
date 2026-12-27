# telegram

TDLib plumbing for the dormant Telegram Integrated Share provider. Standard
builds do not register it (`share/TelegramWiring.h`).

## Main classes
- `TdTransport` — seam; `TdJsonTransport` — real `tdjson.dll` transport.
- `TdRuntime`, `TdRuntimePin.h` — loader and the one accepted TDLib build.
- `telegram::Account` (`TelegramAccount`) — authorization state machine.

## Threading
`TdJsonTransport` runs the blocking `td_receive` loop on its own `QThread`
and hands objects to the owner's thread.

## Dependencies
`security/` (`ShareSecurity`).

Docs: [tdlib-runtime.md](../../docs/tdlib-runtime.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
