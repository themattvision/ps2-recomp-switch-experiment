#pragma once

#include <cstdint>

namespace ps2 {
// The Switch software renderer and on_vblank run on the emulation thread.
// Measure an entire interval, then skip 16 to keep the timer cost low.
struct RasterTiming {
    unsigned phase = 0;
    unsigned samples = 0;
    std::uint64_t ticks = 0;
    double sampled_core_ms = 0;

    bool measuring() const { return phase == 0; }
    void finish_interval(double core_ms) {
        if (measuring()) {
            ++samples;
            sampled_core_ms += core_ms;
        }
        phase = (phase + 1) % 17;
    }
    void clear_report() {
        // Keep the cadence independent of how often the log is written.
        samples = 0;
        ticks = 0;
        sampled_core_ms = 0;
    }
};
inline RasterTiming switch_raster;
}
