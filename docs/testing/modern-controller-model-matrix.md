# Modern controller verification matrix

Use one row per physical setup. Split a grouped row by transport, input mode
and remapper state as hardware becomes available. The [compatibility pilot](../controller-compatibility.md#one-pilot-for-dualsense)
and synthetic replay can verify software behavior only. Keep an untested
combination pending even when another mode on the same pad passes.

| Model | Transport / mode | Required checks | Current status |
|---|---|---|---|
| DualSense | USB, native | Create, Guide, standard controls, reconnect and shared-key evidence | Pending external validation |
| DualSense | Bluetooth, native | Create, Guide, simple/full report transition, sleep/wake, reconnect and shared-key evidence | Pending external validation |
| DualSense | DSX, split by physical transport and emulated mode | Provider visibility, one action per press, mode change while held, no stuck release | Pending external validation |
| Xbox controller | USB | View versus Guide, standard dedup, reconnect | Pending external validation |
| Xbox controller | Bluetooth | View versus Guide, sleep/wake | Pending external validation |
| Xbox controller | Wireless Adapter | receiver unplug/replug, held release | Pending external validation |
| GameSir G7 Pro | available dongle/modes/polling rates | dedicated Capture, probe, gestures, reconnect | **Unverified** |
| 8BitDo Ultimate 2 | USB XInput/DInput | dedicated Capture, extras, mode switch | **Unverified** |
| 8BitDo Ultimate 2 | 2.4 GHz XInput/DInput | Capture, sleep, receiver reconnect | **Unverified** |
| Two controllers | mixed models | independent actions and profiles | Pending external validation |
| Two identical models | same transport | distinct logical IDs and profiles | Pending external validation |

## Recording a physical result

Follow the [hardware test sequence](modern-controller-beta.md#test-sequence).
For each tested row link a reviewed, sanitized compatibility report and record
the following details. Use `unknown` for unavailable metadata and `untested`
for omitted checks.

| Evidence | Record |
|---|---|
| Setup | GameHQ build and package SHA-256, Windows build, model, transport, receiver, mode, driver, firmware and remapper version when known |
| Routing | Observed providers, active source, rule and reason if reported, distinct controls, duplicate or intercepted events and layout warnings |
| Result | Pass, fail or untested per feature, including tap, hold, double/triple tap, chord, reconnect, independent profiles and any remaining limitations |

For `cpo-c03b`, compare key agreement on the same pad and separation for two
identical pads without publishing identifiers. For `nov-33-buttons`, record
Square, Star and Profile separately in each 8BitDo mode. Distinguish a unique
Windows input, a duplicate and no observed input. Silence alone cannot prove
a button is firmware-only.
