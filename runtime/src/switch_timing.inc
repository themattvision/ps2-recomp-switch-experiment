#pragma once

#include <cstdint>

// Diagnostic builds must not overwrite the measurements of the installed game.
#ifdef NX_WORLD_COMPARE
#define NX_LOGS "sdmc:/switch/ProvaMondo/"
#else
#define NX_LOGS "sdmc:/switch/FuoriTutti/"
#endif

namespace ps2::nx_timing {

// Single emulation thread on Switch. Attribute each interval between two
// transitions to its innermost scope. The existing draw timer measures all
// cache and raster work, so use a clock with those ticks removed. This avoids
// two additional counter reads per primitive and works for any packet path.
enum Part { other, ee, iop, vif, vu0, vu1, packet, transfer, count };

template<auto read_tick>
struct Timing {
    std::uint64_t ticks[count]{};
    std::uint64_t draw_ticks{};
    std::uint64_t last{};
    Part current = other;
    bool active = false;

    std::uint64_t outside_tick() const { return read_tick() - draw_ticks; }

    void start(bool sample) {
        active = sample;
        if (active) last = outside_tick();
    }

    void charge() {
        const auto now = outside_tick();
        ticks[current] += now - last;
        last = now;
    }

    void stop() {
        if (active) charge();
        active = false;
    }

    void clear_report() {
        for (auto &t : ticks) t = 0;
        draw_ticks = 0;
        // The EE can preempt into a vblank without unwinding its dispatch.
        // Keep the stack intact across reporting, presentation and sleep.
    }

    std::uint64_t outside_draw_ticks() const {
        std::uint64_t sum = 0;
        for (const auto t : ticks) sum += t;
        return sum;
    }

    void enter(Part next) {
        if (active && current != next) charge();
        current = next;  // A new sample may start inside an unmeasured scope.
    }

    struct Scope {
        Timing &clock;
        Part previous;
        Scope(Timing &clock, Part part) : clock(clock), previous(clock.current) { clock.enter(part); }
        ~Scope() { clock.enter(previous); }
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;
    };
};

} // namespace ps2::nx_timing

#if defined(__SWITCH__) && __has_include(<switch/arm/counter.h>)
#include <switch/arm/counter.h>
namespace ps2::nx_timing {
// libnx declares its helper static inline. Give the template argument one
// identity across translation units, so all scopes share the same clock.
inline std::uint64_t read_counter() { return armGetSystemTick(); }
using CoreTiming = Timing<read_counter>;
inline CoreTiming core;
}
#define NX_TIME_SCOPE(part) const ps2::nx_timing::CoreTiming::Scope nx_time_scope(ps2::nx_timing::core, part)
#else
#define NX_TIME_SCOPE(part) ((void)0)
#endif
