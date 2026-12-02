# security

Release trust shared by the app and the static updater helper.

## Main units
- `ReleaseManifest` — strict, Qt-free reader for the signed release manifest.
- `ReleaseTrust` — Ed25519 verification against the compiled trust table,
  sequence and anti-rollback state; RFC 8032 self-test.
- `ReleaseTrustConfig.h.in` — generated trust table.

Built as the static library `gamehq_release_trust` (top-level
`CMakeLists.txt`); a test-key variant exists only in test builds.

## Threading
Stateless; any thread.

## Dependencies
`core/`. Monocypher (vendored).

Docs: [release-manifest-security-review.md](../../docs/release-manifest-security-review.md), [updater.md](../../docs/updater.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
