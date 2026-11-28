#pragma once
// A guest that waits by polling -- NtYieldExecution in a loop, or a zero
// KeDelayExecutionThread -- turns sched_yield into a busy loop. On the phone that
// was measured (simpleperf, in a match): the main thread and three worker threads
// spent a quarter of all CPU cycles in the kernel yielding, a core each, which
// is heat the thermal governor answers by clocking the whole chip down.
//
// The first few yields of a burst stay plain yields, so a wait that ends at once
// costs nothing extra. A thread that keeps coming back within a fraction of a
// millisecond is spinning, and gets a sleep of a few microseconds that grows to
// a cap. Measured at 60 fps on a cool phone, a 100 us cap cut CPU cycles by a
// fifth but cost about 6 fps, and 30 us after 20000 yields changed nothing.
//
// So the cap is chosen by what the frame can spare. PES17_YIELD_SLEEP_US (or
// files/yield_tuning) fixes it, 0 being plain yields always. Unset, it is
// kAutoSleepUs while the title runs under an FPS limit below the console's 60
// (the frame has slack, and a spin there only waits out the limiter), or while
// the phone reports itself hot (SetYieldHeat, from the thermal status), when
// the clocks are being pulled down anyway and every spinning core makes it
// worse; plain yields otherwise.
//
// iOS (PES17_IOS): the log of a 12-minute match on an A19 Pro counted 1.1 billion
// yields (~1.5 million a second, nearly all from the main thread and the "game"
// thread) and the thermal status was never passed in, so "only while hot" never came.
// The thermal state is now passed in (app.mm), and the policy follows how long a thread
// has been spinning *without a break* rather than how many yields it has made: a wait
// that ends within a millisecond or so costs nothing extra, a long one (a thread idling
// on the GPU or the display) sleeps in steps of microseconds. The warmer the phone, the
// sooner it starts and the longer the sleeps (YieldHeatLevel 0 nominal .. 3 critical).
// SetYieldMode: 0 plain yields (the old behaviour), 1 automatic (default), 2 cooler
// (as if the phone were already warm).
#include "../env.h"
#include "../frame_rate.h"
#include "../log.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <cstdio>
#include <cstring>
#include <cstring>
#include <sched.h>

namespace kernel
{
    constexpr uint32_t kAutoSleepUs = 100;

    // The phone's heat as a level: 0 cool, 1 warm, 2 hot, 3 critical. Android's
    // THERMAL_STATUS_* is folded onto it by SetYieldHeat, iOS's ProcessInfo thermalState
    // is passed straight in by SetYieldHeatLevel.
    inline std::atomic<int>& YieldHeatLevel()
    {
        static std::atomic<int> level{ 0 };
        return level;
    }

    inline std::atomic<int>& YieldMode()
    {
        static std::atomic<int> mode{ 1 };
        return mode;
    }

    // The thermal listener on Android: hot from THERMAL_STATUS_MODERATE (2) up.
    inline void SetYieldHeat(int thermalStatus)
    {
        YieldHeatLevel().store(thermalStatus >= 4 ? 3 : thermalStatus >= 3 ? 2 : thermalStatus >= 2 ? 1 : 0,
                               std::memory_order_relaxed);
    }
    inline void SetYieldHeatLevel(int level) { YieldHeatLevel().store(std::clamp(level, 0, 3), std::memory_order_relaxed); }
    inline void SetYieldMode(int mode) { YieldMode().store(std::clamp(mode, 0, 2), std::memory_order_relaxed); }

    // What the spin waits did since the last call, for the perf line in the log.
    struct YieldStats { uint64_t yields = 0, sleeps = 0, sleptUs = 0; };
    inline std::atomic<uint64_t>* YieldCounters()
    {
        static std::atomic<uint64_t> counters[3]{};
        return counters;
    }
    inline YieldStats TakeYieldStats()
    {
        std::atomic<uint64_t>* c = YieldCounters();
        return { c[0].exchange(0), c[1].exchange(0), c[2].exchange(0) };
    }

    inline void YieldBackoff()
    {
        using Clock = std::chrono::steady_clock;
        thread_local uint32_t spins = 0, napsInBurst = 0;
        thread_local Clock::time_point burstStart{}, last{};
        thread_local uint32_t yields = 0, sleeps = 0, sleptUs = 0;
        // fixed: the cap was given; otherwise it follows the limit, the heat and the mode.
        struct Tuning { uint32_t maxSleepUs; uint32_t freeYields; bool fixed; bool limited; };
        static const Tuning tuning = [] {
            Tuning t{ uint32_t(env::Number("PES17_YIELD_SLEEP_US", 0)), uint32_t(env::Number("PES17_YIELD_SPINS", 32)),
                      env::Text("PES17_YIELD_SLEEP_US") != nullptr, false };
#ifdef PES17_ANDROID
            // files/yield_tuning "<sleep us> <free yields>" overrides, for measuring on the phone.
            if (std::FILE* f = std::fopen("/sdcard/Android/data/com.pes2017.recomp/files/yield_tuning", "r"))
            {
                unsigned a = 0, b = 0;
                if (std::fscanf(f, "%u %u", &a, &b) == 2) { t.maxSleepUs = a; t.freeYields = b; t.fixed = true; }
                std::fclose(f);
            }
#endif
            // PES17_HEAT_SAVER=off|auto|cooler (Documents/env_override): the same choice as the
            // Settings page's Heat saver, for a build without that entry. Read here, on the
            // first spin, because env_override is applied after the Settings are read.
            if (const char* heat = env::Text("PES17_HEAT_SAVER"))
                SetYieldMode(std::strcmp(heat, "off") == 0 ? 0 : std::strcmp(heat, "cooler") == 0 ? 2 : 1);
            // PES17_HEAT_SAVER=off|auto|cooler (Documents/env_override) sets the mode without
            // the Settings page; it is read here, after env_override has been applied.
            if (const char* heat = env::Text("PES17_HEAT_SAVER"))
                SetYieldMode(std::strcmp(heat, "off") == 0 ? 0 : std::strcmp(heat, "cooler") == 0 ? 2 : 1);
            const uint32_t limit = frame_rate::Limit();
            t.limited = limit != 0 && limit < frame_rate::kConsole;
            LOGI("yield: %s", t.fixed ? "sleep cap fixed"
                                      : t.limited ? "sleeping in spins (FPS limit under 60)"
#ifdef PES17_IOS
                                                  : "sleeping in long spins, sooner and longer as the phone warms (iOS)");
#else
                                                  : "sleeping in spins only while the phone is hot");
#endif
            return t;
        }();

        // What this call may do: the sleep cap, the yields a burst gets free and how long
        // a burst must have run before it sleeps at all.
        uint32_t maxSleepUs = 0, freeYields = tuning.freeYields;
        int64_t burstUs = 0;
        const int mode = YieldMode().load(std::memory_order_relaxed);
        if (tuning.fixed) maxSleepUs = tuning.maxSleepUs;
        else if (mode != 0)
        {
            int level = YieldHeatLevel().load(std::memory_order_relaxed);
            if (mode == 2) level = std::max(level, 2);
            if (tuning.limited) { maxSleepUs = kAutoSleepUs; }
#ifdef PES17_IOS
            else
            {
                //                    cool  warm  hot  critical
                static constexpr uint32_t kCap[4]     = { 40, 100, 150, 250 };
                static constexpr int64_t  kBurstUs[4] = { 1500, 300, 100, 0 };
                maxSleepUs = kCap[level];
                burstUs = kBurstUs[level];
            }
#else
            else if (level >= 1) maxSleepUs = kAutoSleepUs;
#endif
        }

        if (maxSleepUs == 0) { sched_yield(); return; }
        const auto now = Clock::now();
        // Anything but a tight loop in between: it was not a spin.
        if (now - last > std::chrono::microseconds(500)) { spins = 0; napsInBurst = 0; burstStart = now; }
        else if (spins < 0xFFFFFFF0u) ++spins;

        const bool longEnough = std::chrono::duration_cast<std::chrono::microseconds>(now - burstStart).count() >= burstUs;
        if (spins < freeYields || !longEnough)
        {
            sched_yield();
            ++yields;
        }
        else
        {
            const uint32_t us = std::min(maxSleepUs, 10u * (napsInBurst + 1));
            ++napsInBurst;
            timespec wait{ 0, long(us) * 1000L };
            nanosleep(&wait, nullptr);
            ++sleeps; sleptUs += us;
        }
        last = Clock::now();
        if (yields + sleeps >= 2048)
        {
            std::atomic<uint64_t>* c = YieldCounters();
            c[0].fetch_add(yields, std::memory_order_relaxed);
            c[1].fetch_add(sleeps, std::memory_order_relaxed);
            c[2].fetch_add(sleptUs, std::memory_order_relaxed);
            yields = sleeps = sleptUs = 0;
        }
    }
}
