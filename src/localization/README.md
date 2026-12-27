# localization

## Main classes
- `LocaleRegistry` — locale manifest (`:/i18n/locales.json`), canonical tags.
- `LanguageManager` — active UI language, translators, QML retranslation.
- `LanguagePreference` — one-time Setup → app language hand-off.
- `StartupLocalization` — translator installed before `App` exists.
- `NativeText` — translation-ID lookup with an English last resort.

## Threading
GUI thread.

## Dependencies
`config/`.

Docs: [docs/localization/architecture.md](../../docs/localization/architecture.md), [extending.md](../../docs/extending.md#add-a-translatable-string-six-layer-chain).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
