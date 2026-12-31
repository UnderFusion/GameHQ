# Controller compatibility

## Provider model

GameHQ shares one controller registry across legacy providers and GameInput.
Sony Raw Input, XInput and the joystick fallback compete for the ordinary
controls. GameInput observes standard controls without dispatching them.
It can deliver extra controls and system buttons. When a legacy provider is
connected, GameInput withholds new Share and Guide presses unless the same
logical controller has a legacy attachment. A release still closes a held cycle.

The registry uses device-specific identifiers or unambiguous topology evidence.
Two identical models can have separate profiles. The [input guide](controller-input.md#cross-provider-integration-t25-073)
describes the limits of identity across providers and reconnects.

## Share, View, and Guide

- **System Share / Capture** is a dedicated system control reported by GameInput or Sony input.
- **View / Back** is the legacy XInput control and is independently bindable.
- **Guide / Home** may be intercepted by Steam, Xbox Game Bar, DSX, or similar software.

An unknown extra button is labeled **Extra Button N**. Its persisted ID includes the anonymous logical controller and an ordered layout signature. Firmware or mode changes that alter the layout require assignment reconfirmation; GameHQ never guesses that an extra button means Capture.

## Probe and compatibility report

In **Settings → Input**, choose **Start 3-second probe** and press the
button once. Check the probe result separately from the copied compatibility
report. The probe can also detect keyboard macros. If nothing arrives, try
another controller mode or close software that may intercept the button.

The report lists runtime status, name, logical ID, VID/PID, providers,
Share/Guide capabilities, extra-button count and layout confirmation state.
A listed capability does not prove that the button reached an action. Review
device names before sharing. See the [hardware matrix](testing/modern-controller-model-matrix.md)
for the evidence needed to verify a particular device and mode.

For Sony devices, the compatibility report and beta diagnostic summary also
show the last valid layout for each live attachment, up to eight. A report
can identify a USB or Bluetooth layout even when the physical transport is
unknown. `evidence=fixture` means a synthetic test covers that format.
`hardware=pending` leaves real-device verification open. The layout rows
contain no device paths, serial numbers or raw button data.

## Wireless and reconnects

USB, Bluetooth, and 2.4 GHz receivers use the same lifecycle. Disconnect, receiver removal, and uncertain state synthesize safe releases and cancel tap/hold/chord and navigation-repeat state. GameInput reports no distinct sleep/wake signal: a controller going to sleep is observed as a normal disconnect and its wake as a reconnect. Strong reconnects restore the profile. A changed firmware mode may legitimately produce a new or reconfirmation-required layout.

## Gestures

Tap + Hold and different exact tap counts can share a control. Press executes on button-down and cannot share that control with timed gestures unless the editor explicitly converts it to Single tap. Multi-tap and combination delays always use the live timing shown in Settings.

GameHQ cannot universally prevent games from receiving the controller while its overlay is open. What it does instead is bounded and measurable: while the overlay is interactive it asks GameInput for the exclusive-foreground policy (`cpo-o06c`), waits for the pad to be neutral before releasing it (`cpo-o06e`), and states its own position per open as `isolation=unavailable`, `isolation=scoped` or `isolation=full-native` (`cpo-o06f`). Which cases are externally verified and which input paths are explicitly not measured is `docs/overlay.md` ("Controller isolation: what is verified, and what is not"); the device-cloaking alternative that was considered and rejected is `docs/design/exclusive-controller-mode.md`.

## Controller compatibility design (t75)

The first implementation explains the existing DualSense decoder's decisions
on the local tree with the pending HID and arbitration changes. The rule has
no authority to route events or change a saved preset.

### Where a change belongs

| Question | Existing owner and boundary |
|---|---|
| How did a reading arrive? | [Gamepad](../src/input/Gamepad.h) publishes legacy edges and a `ControlId::DeviceProfile`. Sony uses `RawInputApi` and optional `SonyHidReader`, Xbox uses `XInputDevice`, and the pending `WinMMDevice` worker uses `HidJoystick`. GameInput retains `IGameInputApi` and its queued callbacks. Use the [backend guide](extending.md#add-a-controller-backend) for a genuinely new OS interface. |
| What did the device expose? | [SupportedPads](../src/input/SupportedPads.h) holds model hints. [DualSenseDeviceInternal](../src/input/DualSenseDeviceInternal.h) selects candidate families. [SonyReportLayout](../src/input/SonyReportLayout.h) locates fields. Decoders, `StickNav` and `ButtonEdges` produce existing [ControlId](../src/input/ControlId.h) values. A rule describes this interpretation only. |
| Which controller sent it? | [ProviderIntegration](../src/input/ProviderIntegration.cpp) registers attachments. [PhysicalControllerRegistry::findMatch](../src/input/PhysicalControllerRegistry.cpp) ranks app-local ID, endpoint, container and root evidence. Keep ambiguous devices separate. Never merge on a model, rule, name, shared receiver or simultaneous press alone. |
| Which source delivers it? | [CapabilityEventRouter](../src/input/CapabilityEventRouter.cpp) pairs system and extra controls per logical device and control. [ControllerArbitration](../src/input/ControllerArbitration.h) governs ordinary backend takeover. Timing and active-source preferences affect delivery only. |
| What should it do? | `BindingRuntime` and `InputPatternRecognizer` handle gestures. `MappingPresetModel` edits presets and `MappingPresetMaterializer` preserves legacy bindings. [MappingAssignmentResolver](../src/input/MappingAssignmentResolver.cpp) checks game, typed controller/slot chain, group default, then built-ins. Preserve [assignment keys, aliases and overrides](mapping-presets.md). |

### Gaps to address

- **Model tests have different purposes.** Sony raw decoding lists specific pairs.
  The joystick fallback accepts any Sony VID or two virtual DS4 pairs for button
  order. Cloak detection deliberately omits `054C:0ECC`. A vendor-defined collection
  on that ID must never become a gamepad. Keep these decisions separate. The model
  comparison in `updateWinMMStandby` only changes polling cadence.
- **A slot can outlive its occupant.** In [WinMMDevice](../src/input/WinMMDevice.cpp),
  `scanControllers` picks the first readable HID candidate. `profile()` passes
  its list index as both provider key and endpoint (`winmm.slotN`). The registry
  regards a nonempty endpoint as strong and [controllerIdentityChain](../src/input/InputEngine_Mapping.cpp)
  can offer a durable preset target. Reordering or replacing hardware could
  therefore select another pad's settings. The registry fixture
  `reusingAJoystickSlotDependsOnEndpointEvidence` checks the same slot with
  absent, distinct and reused endpoint keys. Confirm the full preset path and
  alias migration before changing identity under `cpo-c03b`.
- **Keep provider evidence separate.** A legacy-only route may have no
  GameInput descriptor. The report marks that field unavailable and lists
  the Sony observations separately. A layout alone cannot link a physical
  pad to a GameInput device or prove that a shortcut fired.

### One pilot for DualSense

1. **Describe.** [SonyCompatibility](../src/input/SonyCompatibility.h) pairs
   the model constants in `SupportedPads.h` with a stable rule ID and a decoder
   family. Its fixture list covers exact report shapes. Add a model only after
   checking the provider's collection filter and the decoder. Add independent
   packets to `tst_rawinputflood` for both sources and extend the table checks
   in `tst_sonyreportlayout`. Keep protocol decoding in the existing adapter.
2. **Match.** First require the right provider, gamepad collection and compatible
   descriptor or observed report. Prefer a matching model and mode over model
   alone, then a proven family layout, then generic. Require positive evidence
   for each USB, Bluetooth, receiver or firmware constraint. Missing facts never
   satisfy a constraint. Conflicts and ties fall back to generic with a reason.
   Discovered controls and available callbacks limit every rule. Unknown
   devices stay on existing provider paths. Selective Raw HID still requires
   a probe or binding.
   Never manufacture Capture, Guide or an extra button from a model name.
3. **Compare without routing.** Start with `054C:0CE6` on the Sony path only.
   Reuse `DualSenseDevice::probeDevice` and the existing [report parser](../src/input/DualSenseDevice_ReportDecoding.cpp).
   Each live attachment keeps the source, ID and full length of its last
   accepted report. Export calls the pure lookup on that snapshot and uses
   `SonyReportLayout::locate` and the parser's bounds checks. Keep
   `controlSignature` and `SonyReportQueue::edgeKey` on those same offsets.
   Record transport separately from layout.

   | Report ID / bytes | Expected layout | Axis / button offsets |
   |---|---|---|
   | `0x01` / 64 | USB | 1 / 8 |
   | `0x01` / 10 or padded 78 | Bluetooth simple | 1 / 5 |
   | `0x31` / 78 | Bluetooth full | 2 / 9 |

   Start neutral, set bit `0x10` in the second button byte, switch simple to
   full while held, then clear it. Expect one `gamepad.capture` press and one
   release on either path. Reject truncated fields. Leave unfamiliar shapes
   unverified even if the existing decoder accepts them. Re-evaluate on mode
   or descriptor changes and discard the cache on detach. Add no per-report
   enumeration, table scan, disk access, logging or heap allocation.
4. **Explain.** [Copy report](../src/input/InputEngine_Diagnostics.cpp) and
   [beta diagnostics](../src/input/InputDiagnostics.cpp) request the current
   rows on demand. A neutral pad can change layouts between routing events.
   A typical result is `rule=sony.dualsense reason=gamepad+model+shape layout=dualsense-bt-simple evidence=fixture hardware=pending`.
   Missing layouts, conflicting decoders, unknown models and unverified shapes
   get a generic diagnostic verdict with `evidence=untested`. Only matching
   [hardware evidence](testing/modern-controller-model-matrix.md)
   can support a physical verification claim.

### Reusable regression cases

Each synthetic fixture supplies ordered source, local device token, generation,
relative time and input. Assert expected edges, selected profile, gesture,
action count and final held state independently of the decoder under test.

| Scenario | Existing tests to extend | Required observations |
|---|---|---|
| Decode and fallback | `tst_sonyreportlayout`, `tst_rawinputflood`, `tst_providercontrolmap` | Check the fixtures above through fake Raw Input and direct HID, malformed reports, non-gamepad collections, unknown products and DS4 controls. Preserve hat, stick hysteresis, trigger, generic and View/Back codes. |
| Duplicate sources | `tst_capabilityeventrouter`, `tst_gameinputrouter`, `tst_inputreleasehandoff` | Both provider orders, late copies during slow actions, either participant releasing first, owner loss and stray releases. Expect one action per accepted cycle. Keep uncorrelated system presses shadowed and permit the owed release. |
| Two identical pads | `tst_physicalcontrollerregistry`, `tst_controlleracceptance` | Use distinct endpoints with identical model, name, time and shared receiver. Reverse arrival, overlap holds, remove one, then reuse a slot. Check independent identities and assignments. Test ordinary active-source suppression separately from identity. |
| Reconnect and mode | `tst_gameinputrouter`, `tst_providercontrolmap` | Sleep, unplug while held, stale generations, USB to Bluetooth, receiver and DSX changes. Cancel stale gestures and repeat, ignore old samples, restore proven profiles only and block changed extra layouts until reconfirmed. |
| Gestures and presets | `tst_inputpattern`, `tst_presetswitch`, `tst_presetmaterializer`, `tst_mappingassignmentresolver` | Press, tap, double/triple tap, hold and ordered chord around each threshold. Switch game or preset mid-hold. Check release gating, explicit View/Back, fallback off, unchanged persisted rows and identical resolved actions after restart. |
| Load and loss | `tst_rawinputflood`, `tst_sonyreportqueue`, `tst_gameinputdelivery`, `tst_providercontrolmap` | Compare baseline and pilot with the same idle stream, 8 kHz bursts, short taps and stalled drains. Count device queries, queue peak, overflow, CPU time and p95 edge latency. Require no extra scans, bounded queues, no lost in-budget edges and safe release or neutral recovery after overflow. |

`lateCopyOfAHeldPressActsOnce` varies `endpointId` and `fingerprint` independently
while the active source still holds the button. A held duplicate is rejected
before the comparison. `betterPathTakeoverUsesFingerprint` uses a fresh press
between the mirror and silence thresholds to exercise the comparison itself.

### Optional trace replay

The three-second probe can include keyboard observations and log Sony report
bytes. The beta export's “Controller replay trace” describes clip saves.
Offer a separate opt-in within the existing probe, off by default. Reuse
its UI and duration without activating keyboard or raw logging.
Require explicit copy. Never save or upload automatically.

- Preallocate 64 fixed-size gamepad records for three seconds. Record a
  schema version, sequence, relative time, trace-local device and source
  tokens, generation, lifecycle event, allowlisted rule/shape and control
  changes. Replace embedded device IDs with local tokens. Exclude raw reports,
  keyboard and mouse data, names, serials, persistent hashes, paths and log
  text. Mark gaps or overflow, stop at capacity and clear on dismissal.
- Reject invalid versions, out-of-range values and unordered or incomplete cycles.
  Truncated or sampled captures are diagnostic only. Use synthetic bytes for
  decoding and replay normalized events through the `Gamepad` adapters in
  `tst_inputreleasehandoff` or [FakeGameInputApi](../src/gameinput/FakeGameInputApi.h)
  with synchronous callbacks. Preserve one device token across its correlated
  sources and distinct tokens for ambiguous devices. Reject unknown fields and
  paths. A disconnect can explicitly cancel a pending press.
- Drive time by sequence and relative deadlines in tests. The recognizer uses
  Qt timers and elapsed time, and candidate confirmation uses a single-shot
  timer. A small injectable test clock and scheduler for both are needed for
  deterministic boundary assertions. Never replay into live application actions.

### Rollout for review

First pin the existing behavior and record any failing isolation cases. Next
compare the single pilot in diagnostics and run the same fixtures with it
disabled and enabled. Require identical control streams, routes and preset
results, and investigate CPU or latency changes beyond baseline variation.
Only after separate review and hardware evidence should that one lookup
replace its equivalent branch. Revert to the existing branch on disagreement.
Keep protocol adapters in-tree and ship rules with the build. Exclude
downloadable plug-ins, online rules, new backends, gyro and vibration.

Reuse `ngt-unplug` for HID lifecycle and `ngt-pads` for duplicate handling.
Leave physical identity proof with `cpo-c03b` and the 8BitDo Square, Star and
Profile checks with `nov-33-buttons`. Synthetic tests cannot close those gates.
