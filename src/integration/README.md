# integration

Local `GameHQ.Local.v1` named-pipe protocol (Playnite plugin, second-instance
forwarding).

## Main classes
- `IntegrationService` — server side, external game sessions, commands.
- `LocalIntegrationServer`, `IntegrationProtocol`, `IntegrationMessage` —
  same-user pipe, framing, message model.
- `IntegrationClient` — client used by a second GameHQ instance.
- `LocalPeer` — who is on the other end (also used by the Share provider pipe).
- `ExternalGameContext` — sessions reported by a plugin, read by `GameDetector`.

## Threading
GUI thread (`QLocalServer` / `QLocalSocket`).

## Dependencies
None inside `src/`.

Docs: [integration-protocol.md](../../docs/integration-protocol.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
