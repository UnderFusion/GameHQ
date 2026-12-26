# share

Share Platform: sending a saved capture to a destination.

## Main classes
- `share::Service` (`ShareService`) — one session at a time; the only object
  QML talks to.
- `share::Provider` (`ShareProvider.h`) — the contract every destination
  implements; `ShareProviderRegistry` — ordered list, owns nothing.
- `ShareTypes` — provider-neutral value types. Secret storage and temporary
  sessions are shared with Telegram through `security/ShareSecurity`.
- `providers/` — Clipboard, Discord Desktop and Telegram Desktop (both on
  `DesktopHandoffProvider`), Discord webhook, Telegram Integrated (gated by
  `TelegramWiring`).
- `external/` — `ExternalProviderHost` on the `GameHQ.Share.Provider.v1`
  pipe, `ExternalProvider`, `ExternalProviderProtocol`.

## Threading
GUI thread (network replies, local sockets, processes are event-driven).

## Dependencies
`localization/`, `telegram/`, `config/`, `integration/` (`LocalPeer`).

Docs: [share-platform.md](../../docs/share-platform.md), [share-provider-api-v1.md](../../docs/share-provider-api-v1.md), [extending.md](../../docs/extending.md#add-a-share-provider).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
