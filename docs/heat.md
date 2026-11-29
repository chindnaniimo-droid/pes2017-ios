# Heat on iOS

A 12-minute match log from an A19 Pro showed three things that made the phone run hot, and
one that made the picture flicker. What was changed, and how to see whether it worked.

## What the log showed

- **No thermal input.** `renderer: the scene scale is now ... (heat status 0)` on every line:
  the runtime reads PowerManager's thermal status (Android), and nothing on iOS ever set it.
  Dynamic resolution never saw the heat, and the spin waits only slept "while the phone is
  hot", which never came.
- **1.1 billion `NtYieldExecution` calls** in 12 minutes (~1.5 million a second), from the main
  thread and the `game` thread: busy waiting at full clock.
- **Every guest thread was `QOS_CLASS_USER_INTERACTIVE`** (some sixty of them), so iOS could not
  tell the render path from idle helpers and kept the performance cores clocked up.
- **The scene scale moved 18 times** (1 -> 0.875 -> 1 -> ... -> 0.5 = 640x360). Every move
  rebuilds the full-frame surfaces for a frame.
- **Draws dropped while their pipeline built in the background:** 3022 and 1342 draws in two
  600-frame windows after kick-off. A player, the ball or a piece of the pitch is missing for a
  few frames.

## What changed

| Where | Change |
|---|---|
| `runtime/ios/app.mm` | `NSProcessInfoThermalStateDidChangeNotification` is passed to `vk::renderer::SetThermalStatus` and `kernel::SetYieldHeatLevel`; logged as `ios: thermal state ...`. Heat saver mode (Off / Automatic / Cooler) is read from the Settings page if it has the entry, or from `PES17_HEAT_SAVER` in `Documents/env_override`. Defaults: dynamic resolution on, anisotropic filtering 4x. |
| `runtime/kernel/yield_backoff.h` | Spin waits follow how long a thread has spun without a break: a wait under ~1.5 ms (cool) costs nothing extra; a longer one sleeps 10 us steps up to 40 us (cool), 100 (warm), 150 (hot), 250 (critical), and starts sooner as the phone warms. `PES17_YIELD_SLEEP_US` still fixes it; `PES17_HEAT_SAVER=off\|auto\|cooler` in `Documents/env_override` sets the mode without the Settings page. |
| `runtime/platform.cpp`, `kernel/pes_imports.cpp`, `gpu/vulkan/recorder.cpp` | QoS tiers: main loop, `game` thread, render threads and the recorder are interactive; other guest threads `USER_INITIATED`; `SystemDlcManager` and `FileCriFsExecuteMainThread` `UTILITY`. |
| `runtime/gpu/vulkan/renderer_draw.cpp` | A draw whose pipeline is missing builds it in place within 5 ms a frame (`PES17_PIPELINE_SYNC_MS`, 0 = old behaviour) instead of being dropped. |
| `runtime/ios/perf.cpp` | Start-up prewarm builds up to 400 pipelines / 1.5 s on 8 GB+ phones (a pipeline from the cache took ~1 ms in the log). |
| `runtime/gpu/vulkan/renderer.cpp`, `dynamic_scale.h` | The scene scale does not fall below 12/16 (`PES17_SCALE_FLOOR`) and waits twice as long before stepping up (`PES17_SCALE_UP_WINDOWS`). |
| `runtime/gpu/vulkan/renderer_resolve.cpp` | New log line: `perf: spin waits N yields/s, N sleeps/s (... ms slept/s), heat level N`. |

## How to check

In the next `pes17.log`, compare with the old one: `perf: spin waits` (yields per second should
fall from ~1.5 million to a small fraction once a burst is long), `perf: cpu` (percent of a
core), `ios: thermal state` lines (when it warms up and how fast), `the scene scale is now`
(far fewer lines, none below 0.75), and `skipped: [pipeline compiling asynchronously ...]`
(should be near zero).

If a match loses frames, `PES17_YIELD_SLEEP_US=0` in `Documents/env_override` puts the spin waits
back as they were, and `PES17_PIPELINE_SYNC_MS=0` the pipelines.

## A/B switches (Documents/env_override)

- `PES17_HEAT_SAVER=off`: spin waits as they were (plain yields).
- `PES17_QOS_LEGACY=1`: every hot guest thread back at USER_INTERACTIVE.
- `PES17_PIPELINE_SYNC_MS=0`: draws with a missing pipeline are dropped for a frame again.
- `PES17_ZERO_PHYSICAL=0`: a zero-byte physical allocation is refused as before.

A heavy scene that runs at 35 fps with `cpu` 20-37 ms a frame and `0.00 ms a frame waiting for
the GPU` is limited by the host's draw work and the title's fence waits, not by the GPU: a lower
resolution does not change it.

## Dynamic resolution on iOS: heat only

The setting now turns on the heat rule alone (`PES17_HEAT_SCALE`). The load rule (GPU pass time)
moved the scale nine times in a five-minute match and took it to the floor in replays, and each
move rebuilds the full-frame surfaces (`ApplySceneScale`), which shows as a black flash; the logs
were never GPU-bound. `PES17_LOAD_SCALE=1` in `env_override` brings it back.
