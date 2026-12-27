# Dev Setup & Toolchain

> The toolchain is project-local under `tools/` (git-ignored): no system installs or admin rights are required.

## Layout

| Tool | Version | Location |
|---|---|---|
| Qt (MinGW 64-bit kit) | 6.11.3 | `tools/Qt/6.11.3/mingw_64` |
| MinGW-w64 (GCC) | 13.1.0 | `tools/Qt/Tools/mingw1310_64` |
| CMake | 4.3.3 | `tools/cmake` |
| Ninja | 1.13.2 | `tools/Ninja/1.13.2/ninja.exe` |
| aqt (Qt installer CLI) | 3.3.0 | `tools/aqt.exe` |

## Recreating `tools/` from scratch

```powershell
Set-Location C:\path\to\GameHQ
curl.exe -L -o tools\aqt.exe https://github.com/miurahr/aqtinstall/releases/latest/download/aqt.exe
powershell.exe -ExecutionPolicy Bypass -File packaging\bootstrap-ninja.ps1
# Unzip the Windows x64 CMake archive from Kitware as tools\cmake.
$pin = Import-PowerShellDataFile packaging/qt-toolchain.psd1
$modules = $pin.Modules
& tools/aqt.exe install-qt windows desktop $pin.Version $pin.Architecture -O tools/Qt -m @modules
& tools/aqt.exe install-tool windows desktop $pin.CompilerPackage -O tools/Qt
```

## Configure and build

Compiler internals belong in `out/`; `build/` is reserved for the clean local
portable package.

```powershell
. ./packaging/resolve-qt.ps1
. ./packaging/resolve-ninja.ps1
$kit = Resolve-GameHQQtKit -Root $PWD.Path -QtPrefix $env:GAMEHQ_DEV_QT_PREFIX
$ninja = Resolve-GameHQNinja
$env:PATH = "$($kit.CompilerBin);$($kit.Bin);$env:PATH"
& tools/cmake/bin/cmake.exe -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Debug `
  "-DCMAKE_PREFIX_PATH=$($kit.Prefix)" "-DQt6_DIR=$($kit.Prefix)/lib/cmake/Qt6" `
  "-DCMAKE_C_COMPILER=$($kit.CompilerBin)/gcc.exe" `
  "-DCMAKE_CXX_COMPILER=$($kit.CompilerBin)/g++.exe" `
  "-DCMAKE_MAKE_PROGRAM=$ninja"
& tools/cmake/bin/cmake.exe --build out
```

`Resolve-GameHQNinja` is the one Ninja resolver (`start.bat`, clean-source
validation and CI use it too): `-NinjaPath`, `NINJA_EXE`, the pinned
`tools/Ninja/1.13.2/ninja.exe`, the older `tools/ninja.exe`, then `PATH`.

`start.bat` and `tools/i18n/sync.ps1` default to the checked-in pin. For local
compatibility work, set `GAMEHQ_DEV_QT_PREFIX` to an explicit older MinGW Qt
kit directory. `start.bat` reconfigures when its cache points at a different
kit. Release packaging requires the pinned version.

Pseudo-locales are off in this configuration. Add
`-DGAMEHQ_ENABLE_PSEUDO_LOCALES=ON` to expose the development-only `en-XA` and
`ar-XB` locales in the language selector; `start.bat` already does. Release and
CI configurations must leave it off (see
[localization/architecture.md](localization/architecture.md) section 8).

## Build dependencies

`App` wires production services, and UI code calls those service interfaces.
Storage and platform adapters can use shared domain types and policies.
Shared domain code has no dependency on UI, storage, or platform services.
The `gamehq_game_identity` library starts this split with a single translation
unit and a public dependency on Qt Core. Its tests link the same target as
GameHQ. Test signers and test trust libraries stay on the test side of the
build graph.

Configuration requires Qt 6.8 because the QML module uses policy QTP0004.

## Assemble runtime and run

The real executable needs its Qt libraries, plugins, and QML imports in one
runtime tree. Assemble them below `build/app/`, then use the root launcher:

```bat
powershell -ExecutionPolicy Bypass -File packaging\assemble-package.ps1 -BuildDirectory out -Destination build -PreserveUserData
build\GameHQ.exe
```

Normally run `start.bat` instead. It configures `out/` when missing, performs an
incremental build, safely refreshes the clean `build/` package while preserving
captures and application data, and restarts GameHQ.

Portable dev data lands in `build/gamehq-data/` and captures in
`build/Captures/` (see [storage.md](storage.md)). Package structure and release
assembly are documented in [packaging.md](packaging.md).

## Tests

Use the regression evidence runner for a revision-bound receipt or a
desktop-safe checkpoint. [Regression and release evidence](testing/regression-evidence.md)

Automated tests are opt-in, so a normal build and `start.bat` are unaffected.
Configure once with the flag on, then build and run:

```sh
tools/cmake/bin/cmake.exe -S . -B out -DGAMEHQ_BUILD_TESTS=ON
tools/cmake/bin/cmake.exe --build out
tools/cmake/bin/ctest.exe --test-dir out --output-on-failure
```

Enabling tests also generates the pseudo-locale catalogs into
`out/pseudo-i18n/` for `tst_pseudolocales` and `tst_i18npseudo`. They are used by
the test targets only and are still not embedded into `GameHQ.exe` unless
`-DGAMEHQ_ENABLE_PSEUDO_LOCALES=ON` is passed as well.

`ctest` prepends the Qt runtime directory to each test's `PATH` itself
(`ENVIRONMENT_MODIFICATION` in `tests/CMakeLists.txt`), so the command above
needs no environment setup. Without it Windows answered with one modal
"Qt6Core.dll was not found" box per test and `ctest` hung until each was
dismissed.

Running a test exe **directly** still needs Qt on `PATH`. In Git Bash use POSIX
paths — a `I:/...`-style entry is not translated and the test dies with
`0xc0000135` (DLL not found):

```sh
export PATH="/i/PROJECTS/Apps/GameHQ/tools/Qt/6.11.3/mingw_64/bin:/i/PROJECTS/Apps/GameHQ/tools/Qt/Tools/mingw1310_64/bin:$PATH"
```

Tests that reach `GameIconCache::iconPathForExecutable` must use `QTEST_MAIN`
(a `QApplication`). Its `QFileIconProvider` fallback is a QtWidgets class and
segfaults under `QTEST_GUILESS_MAIN`.

Every test carries a CTest `TIMEOUT`: 120 s by default, 300 s for the ones that
drive child processes (`tst_integrationservice`, `tst_integrationclient`,
`tst_portableprofileimporter`) and 600 s for the updater end-to-end pair
(`tst_updatertransaction`, `tst_updateinstaller`). Without a bound, one hung
test consumes the whole CI job budget and reports nothing useful.

CI also re-runs the concurrency-sensitive suites in three separately
reported rounds.
A race in an IPC handshake, an interrupted update, importer recovery, capture
naming or database repair passes most runs; one green run is not evidence it is
gone. Run the same command locally before touching any of those paths.

The Playnite plugin pins its minimum SDK in `integrations/playnite/global.json`,
so `dotnet restore --locked-mode` and `dotnet test` fail loudly on an SDK older
than the projects need instead of producing a subtly different build.

Test exes land in `out/` and can be run directly (`./out/tst_gameidentity.exe`).
Their console output is not always captured when run from a tool-driven shell;
`-o file,txt` writes the full per-test report regardless:

```sh
./out/tst_gameidentity.exe -o results.txt,txt
```

Scope is **pure logic only** — no database, no GUI, no game process:
`tst_gameidentity` (folder names, identity keys, path→game inference),
`tst_configmanager` (defaults vs overrides, reset, save/reload, forward
compatibility) and `tst_gamerowrepair` (duplicate display-name preference).
Each test links the narrow shared libraries it needs and compiles fixture
sources directly where no shared target exists.

Sources that many tests need (settings, storage, input diagnostics and binding
tables, replay export, the share core) are static libraries in
`src/CMakeLists.txt`, compiled once for the app and the tests. Link the library
instead of listing such a source again; both together can define its symbols twice.
Compile definitions of the app or of one test do not reach these libraries, so a
source that depends on one stays out of them.

There is no memory-checking (sanitizer) build. The project's MinGW GCC 13.1 kit
ships without the runtime libraries: linking any program with
`-fsanitize=address`, `undefined`, `thread` or `leak` fails with
`cannot find -lasan` (`-lubsan`, `-ltsan`, `-llsan`). Such a build needs a
different toolchain together with a Qt kit built for it.

The one deliberate exception is storage: correctness there is about what
survives a failure, which cannot be checked without a real database. Those
tests use a throwaway SQLite file under `QTemporaryDir`. `tst_capturedatabaserepair`
injects a failure into each durable step of the startup repair pass with a
SQLite trigger that raises `ABORT`, then asserts the whole pass rolled back —
including the "repairs done" marker, so the pass is retried instead of skipped
forever.

`tst_rawinputflood` is the second exception, for the same reason in a different
shape: it drives the real `DualSenseDevice` through the injectable
`RawInputApi` seam, because the property under test — a controller polling at
8000 Hz costs one header read and one hash lookup, with no payload fetch and no
allocation — only exists in the backend, and a real `HRAWINPUT` cannot be
fabricated. The fake overrides every OS call, so the test never touches the
machine's devices; it links the Win32 implementation only because the
production constructor references it. It also replaces the global
`operator new` to count allocations. That counter sees this executable's own
allocations, not Qt's (those happen inside `Qt6Core.dll`), so the seam's
payload-read counter — not the allocation count — is the primary evidence.

## MSVC note

For a release hardening pass, configure a new build directory with
`GAMEHQ_BUILD_TESTS=ON`, build its default target (the application and every
test executable), then run `ctest --test-dir <build-directory> --output-on-failure`.
The normal CTest run includes the QML interface-scaling and overlay-layout
suites. `tst_recentui` executes the shipped sidebar and modal-routing functions;
`tst_overlaynative` loads the shipped overlay, viewer and toast QML against a
separate Win32 target process. Native tests use the interactive desktop and
temporarily move focus and the cursor. Physical controller delivery and the
cross-monitor case on a single-screen machine remain separate evidence.

The production project currently uses the MinGW raw-ABI path for Windows
Graphics Capture and Media Foundation. CMake remains compiler-agnostic if a
future migration to an MSVC Qt kit becomes useful.
