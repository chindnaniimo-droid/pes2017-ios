# The iOS layer

The iOS build reuses the Android layer's seam (`runtime/android/android.h`):
it is compiled with both `PES17_ANDROID` and `PES17_IOS` defined, so the
shared runtime takes its mobile paths -- a window handed over by the app, a
Vulkan library opened at run time, the touch/pad merge in
`runtime/android/input.cpp`, the log in `runtime/android/log.cpp` -- and this
folder supplies what Android supplied through JNI and the NDK:

| file | replaces | what it does |
|---|---|---|
| `app.mm` | `android/jni.cpp`, the Kotlin app | `main()`, the UIKit app, the game thread, paths, pads, text entry |
| `window.cpp` | `android/window.cpp` | the CAMetalLayer the presenter draws to, as an opaque `ANativeWindow*` |
| `audio.mm` | `android/audio.cpp` | a RemoteIO audio unit fed by the mixer, 5.1 downmixed to stereo |
| `driver.cpp` | `android/driver.cpp` | opens MoltenVK (embedded as `Frameworks/MoltenVK.framework`) |
| `perf.cpp` | `android/perf.cpp` | memory-sized defaults; QoS instead of affinity |
| `touch.mm` | the app's touch overlay | on-screen buttons and sticks feeding `android::input::SetTouchPad` |

The game files (`default.xex`, every `.cpk`, `nxeart`) are copied into the
app's Documents folder, `game/` inside it, with the Files app. Saves, caches and
`pes17.log` live beside it.
