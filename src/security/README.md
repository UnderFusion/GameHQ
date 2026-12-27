# security

Release trust shared by the app and the static updater helper, plus the
separate credential-storage service shared by Share and Telegram.

## Main units
- `ReleaseManifest` — strict, Qt-free reader for the signed release manifest.
- `ReleaseTrust` — Ed25519 verification against the compiled trust table,
  sequence and anti-rollback state; RFC 8032 self-test.
- `ReleaseTrustConfig.h.in` — generated trust table.
- `ShareSecurity` — Windows credentials and temporary share-session storage.

The release code builds as `gamehq_release_trust` (top-level
`CMakeLists.txt`), with a test-key variant only in test builds.
`ShareSecurity` is separate and is not linked into the updater helper.

## Threading
Release verification is stateless and can run on any thread. Share and
Telegram own their credential and session lifetimes.

## Dependencies
Release trust uses `core/` and vendored Monocypher. Share credentials depend
on the provider-neutral share values, Qt and the Windows credential API.

Docs: [release-manifest-security-review.md](../../docs/release-manifest-security-review.md), [updater.md](../../docs/updater.md).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
