# Auxiliary localization boundaries

Plan item `p4-7 / LANG-04G` audited every independently packaged runtime,
installer, build helper, release tool, and standalone script. The structured
source of truth is `i18n/surface-inventory.json`; this document explains the
decisions. Qt catalogs remain exclusive to the main desktop application.

The only permitted classifications are `localized now`, `developer/log-only`,
`English-by-policy`, and `deferred follow-up`.

## Verified component inventory

| ID | Runtime and package boundary | User visibility and locale source | Native mechanism and fallback | Classification |
|---|---|---|---|---|
| `playnite-plugin-runtime` | .NET Framework 4.6.2/WPF, built by MSBuild and shipped as `GameHQ.Playnite.dll` plus `extension.yaml` in a `.pext` | Settings, menu, dialogs, validation, states, and diagnostics consume Playnite's active UI locale; static manifest name remains a protected product name | Sixteen Playnite XAML dictionaries, `DynamicResource`, and `ResourceProvider.GetString`; package-local `en_US.xaml` is complete fallback | `localized now` |
| `win32-launcher` | Static C++/Win32 `GameHQLauncher`, shipped as package-root `GameHQ.exe` | Startup, active-update and recovery messages use the persisted `ui.language` or the Windows preferred UI languages | Sixteen embedded Win32 `STRINGTABLE` blocks selected with `LoadStringW`; missing locales or keys fall back to en-US | `localized now` |
| `updater-helper-process` | Static C++ console `GameHQUpdater`, shipped as package-root `GameHQUpdater.exe` | Normal launches are detached; a failed interactive recovery can show the localized message passed by the launcher | Win32 message box displays the launcher-provided text; stdout/stderr and logs remain stable English diagnostics | `localized now` |
| `inno-installer` | Inno Setup script, shipped as standalone Setup and Uninstall executables | A manifest-generated mapping exposes all sixteen launch locales; Inno owns selection and `p5-3` owns first-launch handoff | Pinned 7.1.0 x64 bundled `.isl` files, explicit source fallbacks, and eleven generated GameHQ `[CustomMessages]`; handoff and final acceptance remain | `deferred follow-up` |
| `gameinput-runtime-probe` | Standalone C++ console probe, never shipped as an app dependency | Developer/validation console output only; no locale input | None; stable English diagnostics | `developer/log-only` |
| `release-manifest-tool` | .NET 8 console signing/verification tool for maintainers | Developer and release-automation output only; no locale input | None; stable English diagnostics | `developer/log-only` |
| `automation-scripts` | PowerShell, Python, and GitHub Actions under `packaging/`, `integrations/playnite/packaging/`, `tools/`, and `.github/workflows/` | Developer, CI, packaging, i18n, media-inspection, and manual-validation output only; no locale input | None; stable English command output and errors | `developer/log-only` |
| `packaged-documentation` | Independently authored Markdown/YAML READMEs, changelogs, checklists, licenses, and marketplace metadata | Read directly by users or maintainers; no runtime locale reaches these files | Separately authored locale documents if later approved; English source document is fallback | `English-by-policy` |

## Deferred owners and limits

### `inno-installer`

- Owner: existing `p5-2` through `p5-4 / LANG-05` items.
- Scope: translate custom messages, hand off the selected first-launch locale,
  and automate installer acceptance; `p5-1` completed the sixteen-locale mapping.
- Acceptance: sixteen-locale clean-install, upgrade, error, uninstall, and silent-mode
  scenarios pass without changing the app's established language on upgrade.

## Runtime boundary policy

The shared `i18n/locales.json` registry and terminology policy may inform locale
tags and wording, but each process uses its native resource loader. Playnite
never reads Qt catalogs, the launcher never links Qt, Inno owns installer text,
and the updater's English protocol/log output stays byte-stable. The app maps
update failures to application message IDs. If the launcher starts interactive
recovery before the app can run, it passes its already localized recovery error
to the helper.

## Machine-checkable coverage

`tools/i18n/test_auxiliary_surfaces.py`, registered as
`tst_auxiliarysurfaceaudit`, validates the four-way classification and required
boundary fields. It discovers every non-Qt executable target, Playnite/tool
`.csproj`, packaging/release/i18n/manual-validation script, and CI workflow,
then fails if a discovered component is not covered. Targets declared inside an
`if(GAMEHQ_BUILD_TESTS)` block are skipped: they exist only in a test build, are
never packaged, and so are not product surfaces. Everything a release ships
stays in scope. It also pins the resource-driven launcher dialogs, recovery text
in all sixteen native resource blocks, Playnite user-facing markers, the
updater's localized recovery handoff, and the installer's still-deferred
language state so implementation changes must update the inventory deliberately.
