# GameHQ Documentation

Technical and product documentation for contributors and maintainers.

## Start here

- [Getting Started](getting-started.md) — screenshots, replay, overlay, bindings, and controller probe.
- [Controller Compatibility](controller-compatibility.md) — providers, Share/View, extras, reconnects, and reports.
- [Development Setup](dev-setup.md) — toolchain, configure, and build steps.
- [Architecture](architecture.md) — module map, dependency rules, data flow, and repository layout.
- [Extending GameHQ](extending.md) — recipes: add a setting, an action, a Share provider, a controller backend, a translatable string.
- [Product Specification](product-spec.md) — intended behavior and user flows.
- [Packaging & Distribution](packaging.md) — clean portable release layout and the packaging script inventory.
- [Security & Privacy](security-and-privacy.md) — local data, network behavior, elevation, and reporting.
- [Download Verification](download-verification.md) — official artifacts, hashes, signatures, and Windows warnings.
- [Troubleshooting](troubleshooting.md) — Windows trust, installer conflicts, and HidHide guidance.
- [Licensing](licensing.md) — GPL core scope, MIT exceptions, corresponding source, and branding.
- [Dependency Licenses](dependency-licenses.md) — shipped-component and asset provenance audit.
- [Privacy Data Flows](privacy-data-flow.md) — current endpoints and gates for future AI/cloud features.
- [Maintainer Privacy](maintainer-privacy.md) — public identity boundary and private SignPath workflow.

Each `src/<module>/` folder also has a short `README.md` (purpose, main
classes, threading, dependencies).

## Subsystems

| Document | Topic |
|---|---|
| [branding.md](branding.md) | Product identity and naming |
| [capture-engine.md](capture-engine.md) | Screenshots, Windows Graphics Capture, encoder, audio and HDR |
| [controller-input.md](controller-input.md) | Controllers, keyboard, mouse, gestures, and bindings |
| [database.md](database.md) | SQLite schema, migrations, and delete rules |
| [design-system.md](design-system.md) | Visual tokens, components, focus, and motion |
| [integration-protocol.md](integration-protocol.md) | Local `GameHQ.Local.v1` pipe used by the Playnite plugin and updater signals |
| [mapping-presets.md](mapping-presets.md) | Named mapping presets semantics contract |
| [notifications.md](notifications.md) | In-app toast notifications |
| [overlay.md](overlay.md) | In-game overlay behavior, constraints, and controller isolation |
| [portable-import-inventory.md](portable-import-inventory.md) | Portable-to-installed profile import path rewrite contract |
| [replay-buffer.md](replay-buffer.md) | Rolling capture ring, config, timing, and MP4 export |
| [settings-reference.md](settings-reference.md) | Every setting: key, default, when it takes effect (generated) |
| [share-platform.md](share-platform.md) | Sharing saved captures: Share flow, providers, and safety rules |
| [share-provider-api-v1.md](share-provider-api-v1.md) | Contract for external Share destination providers |
| [sound-system.md](sound-system.md) | Sound events and settings |
| [storage.md](storage.md) | Portable paths, capture folders, legacy-name adoption, and cleanup |
| [tdlib-runtime.md](tdlib-runtime.md) | Optional TDLib runtime for the dormant Telegram Integrated provider |
| [threading-and-lifecycle.md](threading-and-lifecycle.md) | Threads, startup and exit order, shutdown waits, file deletion, crash recovery, error conventions |
| [updater.md](updater.md) | Update check, download, verification, helper modes, and safe install |

## Design notes and decisions

| Document | Topic |
|---|---|
| [adr/0001-third-party-modules.md](adr/0001-third-party-modules.md) | ADR: future third-party module boundary |
| [design/capture-source-method.md](design/capture-source-method.md) | Another capture method: interface, cost, and why it is not built |
| [design/exclusive-controller-mode.md](design/exclusive-controller-mode.md) | Exclusive controller mode design (not implemented beyond the GameInput policy) |
| [design/gameinput-spike.md](design/gameinput-spike.md) | GameInput go/no-go spike report |
| [technical-audit.md](technical-audit.md) | July architecture audit snapshot |
| [audit/t45-profiling/README.md](audit/t45-profiling/README.md) | Resource profiling recipe and reference measurements |
| [security-boundary-audit.md](security-boundary-audit.md) | Dependency pins, runtime inclusion, and trust boundaries |
| [release-manifest-security-review.md](release-manifest-security-review.md) | Approved Ed25519 dependencies, verification contract, and trust boundary |

## Working notes (local, not published)

A maintainer's checkout may also hold local notes, indexed in
`docs/memory/MEMORY.md`: build environment, tooling quirks and investigation
records. `docs/memory/` and `docs/plans/` are excluded from version control and
never published. Copies in `docs/memory/archive/` are history only.

Published guidance always lives in this file and the documents it lists. Where a
local note disagrees with a published document, the published document wins.

## Localization

| Document | Topic |
|---|---|
| [localization/architecture.md](localization/architecture.md) | Localization architecture and contract |
| [localization/CONTRIBUTING.md](localization/CONTRIBUTING.md) | Contributing a locale |
| [localization/agent-translation-protocol.md](localization/agent-translation-protocol.md) | Translation-agent protocol |
| [localization/contextual-translation-quality.md](localization/contextual-translation-quality.md) | Contextual translation quality rules |
| [localization/surface-inventory.md](localization/surface-inventory.md) | Localized surface inventory |
| [localization/auxiliary-surfaces.md](localization/auxiliary-surfaces.md) | Auxiliary localization boundaries |
| [localization/installer-custom-messages.md](localization/installer-custom-messages.md) | Installer CustomMessages |
| [localization/installer-language-map.md](localization/installer-language-map.md) | Installer language map |
| [localization/release-readiness.md](localization/release-readiness.md) | Localization release readiness |

## Testing and evidence

| Document | Topic |
|---|---|
| [testing/regression-evidence.md](testing/regression-evidence.md) | Regression and release evidence runner |
| [testing/acceptance-matrix.md](testing/acceptance-matrix.md) | Hardware acceptance matrix (feedback reliability wave) |
| [testing/capture-38-40/README.md](testing/capture-38-40/README.md) | Windows capture acceptance (#38-#40); [receipt](testing/capture-38-40/receipt.md) |
| [testing/modern-controller-beta.md](testing/modern-controller-beta.md) | Modern controller hardware beta |
| [testing/modern-controller-model-matrix.md](testing/modern-controller-model-matrix.md) | Modern controller verification matrix |
| [testing/controller-reporter-response-drafts.md](testing/controller-reporter-response-drafts.md) | Controller reporter response drafts |
| [testing/feedback-wave-beta.md](testing/feedback-wave-beta.md) | 0.7.8 local acceptance package |
| [testing/dsx-switching-0.7.8.md](testing/dsx-switching-0.7.8.md) | 0.7.8 DSX switching investigation and owner evidence |
| [share-smoke-check.md](share-smoke-check.md) | Short Share owner check for the current beta |
| [share-acceptance-full-rc.md](share-acceptance-full-rc.md) | Full Share acceptance matrix for the release candidate |
| [share-discord-social-sdk-feasibility.md](share-discord-social-sdk-feasibility.md) | Discord Social SDK contact sharing feasibility research |

## Project maintenance

| Document | Topic |
|---|---|
| [roadmap.md](roadmap.md) | Product direction and shipped lines |
| [versioning.md](versioning.md) | Version and release rules, current release status |
| [code-signing-policy.md](code-signing-policy.md) | Signing roles, key handling, and Beta/Stable gates |
| [signpath-application.md](signpath-application.md) | Prepared open-source signing application evidence |
| [licensing-audit.md](licensing-audit.md) | Authorship and contribution-authority evidence |

## Release notes (GitHub release bodies)

| Document | Topic |
|---|---|
| [releases/0.8.4-beta1.md](releases/0.8.4-beta1.md) | 0.8.4 Beta 1 — window styles without the Windows title bar |
| [releases/0.8.3.md](releases/0.8.3.md) | 0.8.3 Stable — current stable — and the Beta 1-3 summary |
| [releases/0.8.3-beta3.md](releases/0.8.3-beta3.md) | 0.8.3 Beta 3 — screenshots, recording stability, replay recovery, library and controller fixes |
| [releases/0.8.3-beta2.md](releases/0.8.3-beta2.md) | 0.8.3 Beta 2 — recording diagnostics and clip recovery |
| [releases/0.8.3-beta1.md](releases/0.8.3-beta1.md) | 0.8.3 Beta 1 — replay storage maintenance |
| [releases/0.8.2.md](releases/0.8.2.md) | 0.8.2 Stable and the Beta 1-11 changelog |
| [releases/0.8.2-beta11.md](releases/0.8.2-beta11.md) | 0.8.2 Beta 11 |
| [releases/0.8.2-beta10.md](releases/0.8.2-beta10.md) | 0.8.2 Beta 10 |
| [0.8.2 Beta 9](releases/0.8.2-beta9.md), [Beta 8](releases/0.8.2-beta8.md), [Beta 7](releases/0.8.2-beta7.md), [Beta 6](releases/0.8.2-beta6.md), [Beta 5](releases/0.8.2-beta5.md), [Beta 4](releases/0.8.2-beta4.md), [Beta 3](releases/0.8.2-beta3.md) | Earlier 0.8.2 betas |
| [releases/0.8.0-beta1.md](releases/0.8.0-beta1.md) | Clip audio repair and cumulative changes since stable 0.7.9 |
| [releases/0.7.10-beta1.md](releases/0.7.10-beta1.md), [0.7.10-beta2.md](releases/0.7.10-beta2.md) | Xbox mode with Playnite; controller shortcuts in non-Steam games |
| [releases/0.7.9-beta4.md](releases/0.7.9-beta4.md) | External controller testing prerelease |
| [releases/0.7.8.md](releases/0.7.8.md) | 0.7.8 notes, with [summary](releases/0.7.8-summary.md), [localized summaries](releases/0.7.8-summary.l10n.md) and [evidence inventory](releases/0.7.8-evidence.md) |

In-app release notes live in `assets/release-notes/versions/`; see
[versioning.md](versioning.md).

When implementation changes behavior, update the relevant document in the same
pull request.
