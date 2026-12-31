# MaaFramework + HarmonyOS uinput input layer

This repository is a source snapshot of [MaaXYZ/MaaFramework](https://github.com/MaaXYZ/MaaFramework)
at commit `972a31a0eadf932238f2ec17b99e7576aa55998f`, with the HarmonyOS control unit's
input layer rewritten to use `uinput` instead of `uitest uiInput`, and a workflow that
builds Windows x64 and Windows ARM64 packages.

It exists to build and inspect the patch; upstream is the reference implementation.

## What changed

`source/MaaHarmonyOSControlUnit/Input/HdcShellInput.{h,cpp}`

The device only offers composite commands — a single `uinput` invocation has to carry the
whole press-hold-move-release, and no press state survives between two `hdc shell` calls.
The input layer therefore accounts for a press on the host and commits it once, on the
matching up event:

| Situation | Command |
| --- | --- |
| Moved while pressed | `uinput -T -m <press x> <press y> <last move x> <last move y> <held ms>` |
| No move, held `< 300 ms` | `uinput -T -c <x> <y>` |
| No move, held `>= 300 ms` | `uinput -T -d <x> <y> -i <held ms> -u <x> <y>` |
| Key tapped / held | `uinput -K -d <key> -i <held ms or 50> -u <key>` |

- `get_features()` now reports `MaaControllerFeature_UseMouseDownAndUpInsteadOfClick` and
  `MaaControllerFeature_UseKeyboardDownAndUpInsteadOfClick`, so the framework composites
  `Click` / `ClickKey` itself and `MultiSwipe` is no longer rejected up front.
- `touch_down` / `touch_move` / `key_down` only record state and return success without
  touching the device; `touch_up` / `key_up` inject the single command and return its real
  result, so a rejected or dropped command surfaces as a failed action.
- Only `contact == 0` (the framework's first finger) is accepted. `uinput -T -m` can drive
  up to three fingers inside one invocation, but the framework issues commands per contact
  and never batches them, so a second contact fails explicitly instead of being merged.
- Hover (`only_hover`) stays unsupported: a `uinput` move always contains a press and a
  release. `InputText` keeps `uitest uiInput text` because `uinput -K -t` accepts ASCII only.

Docs updated to match: `docs/{zh_cn,en_us}/2.2-集成接口一览.md` / `2.2-IntegratedInterfaceOverview.md`,
`docs/{zh_cn,en_us}/2.4-控制方式说明.md` / `2.4-ControlMethods.md`,
`include/MaaFramework/MaaDef.h`.

## Tests

`test/harmonyos_test/**` was updated for the new contract: `get_features` expectations,
down/move no longer fail, the negative action list drops touch and key actions, hover and
multi-finger stay negative, and every command assertion now matches the committed
`uinput` form (duration-tolerant, because the held time is measured).

## Build

`.github/workflows/harmonyos-uinput.yml` runs on `workflow_dispatch` / push to `main`:

1. `test-harmonyos` — Windows x64 Debug build with `BUILD_HARMONYOS_TEST=ON`, then
   `ctest -R '^MaaHarmonyOS'` against the offline fake-hdc harness.
2. `build-windows` — RelWithDebInfo build for `x64` and `ARM64` with every controller but
   Win32 / gamepad / harmony / custom / record / replay turned off, asserting that the
   install tree contains both `MaaFramework.dll` and `MaaHarmonyOSControlUnit.dll`.

Artifacts: `MaaFramework-harmonyos-win-x64`, `MaaFramework-harmonyos-win-arm64`.

## Snapshot scope

Only `source/MaaUtils` is vendored; the other upstream submodules are absent, and the
workflow turns off every feature that needs them (`WITH_IOS_CONTROLLER`,
`WITH_BROWSER_CONTROLLER`, `WITH_QUICKJS_BINDING`, `WITH_ADB_CONTROLLER`, the bindings) so
`tools/maadeps-download.py` is the only bootstrap step. `BUILD_PIPELINE_TESTING` is also off:
it pulls in `test/TestingDataSet`, a separate data repository that this patch does not need —
the HarmonyOS suite carries its own pipeline JSON.

## Not covered

- No real HarmonyOS device was used: the fake hdc asserts the command strings, not the
  on-device effect.
- Long-press timing, drag smoothing and key hold behaviour on hardware are unverified.
- `MultiSwipe` with more than one finger stays unsupported, as documented above.
