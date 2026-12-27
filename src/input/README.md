# input

Controllers, keyboard and mouse: device backends, the binding model, gesture
recognition, mapping presets and input diagnostics.

## Main classes
- `InputEngine` (+ `_Arbitration`, `_HidHide`, `_Mapping`) — owns the
  backends and dispatches actions; `Gamepad` is the backend interface.
- Backends: `DualSenseDevice` (Sony Raw Input behind `RawInputApi`),
  `SonyHidReader` + `SonyReportQueue` (opt-in direct HID), `XInputDevice`,
  `WinMMDevice`, `MouseHookDevice`, `HotkeyManager`, `SelectiveRawHidFallback`.
- Routing: `ProviderIntegration`, `PhysicalControllerRegistry`,
  `CapabilityEventRouter`, `ControllerArbitration`, `OverlayInputPolicy`.
- Bindings: `ActionCatalog`, `ControlId`, `DefaultBindings`,
  `BindingResolver`, `BindingRuntime`, `InputPatternRecognizer`,
  `BindingEditorModel` (QML).
- Presets: `MappingPresetModel`, `MappingPresetMaterializer`,
  `MappingAssignmentResolver`, `GameSessionPresetBinder`.
- Diagnostics: `InputDiagnostics`, `InputRateMonitor`,
  `EventLoopStallMonitor`, `PerfTrace`, `HidCloakMonitor`.

## Threading
Dispatch and Raw Input (`WM_INPUT`) on the GUI thread. Own threads: WinMM
sampler, low-level mouse hook (installed lazily), one reader per Sony HID
pad, and a one-thread Sony PnP scan pool. All deliver to the GUI thread.

## Dependencies
`storage/` (binding and preset persistence), `localization/`, `gameinput/`,
`core/`, `config/`, `capture/` (one include).

Docs: [controller-input.md](../../docs/controller-input.md), [mapping-presets.md](../../docs/mapping-presets.md), [extending.md](../../docs/extending.md#add-an-action).

Module map: [docs/architecture.md](../../docs/architecture.md#module-map). Threads and shutdown: [docs/threading-and-lifecycle.md](../../docs/threading-and-lifecycle.md).
