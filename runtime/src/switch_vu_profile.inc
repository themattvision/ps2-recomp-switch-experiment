#pragma once

#include "switch_timing.inc"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace ps2::nx_timing {

// One table per report, keyed by the address-independent program hash.
// The emulation thread does no allocation or sorting during dispatch.
struct VuPrograms {
    struct Row {
        std::uint64_t key{}, ticks{};
        unsigned calls{};
    };
    static constexpr unsigned capacity = 256, shown = 8;
    Row rows[capacity]{}, overflow{};
    std::uint64_t ticks{};
    unsigned calls{};

    void add(std::uint64_t key, std::uint64_t elapsed) {
        ++calls;
        ticks += elapsed;
        Row *row = &overflow;
        for (unsigned i = 0; i < capacity; ++i) {
            auto &candidate = rows[(key + i) % capacity];
            if (!candidate.calls || candidate.key == key) {
                row = &candidate;
                row->key = key;
                break;
            }
        }
        ++row->calls;
        row->ticks += elapsed;
    }

    template<class Clock, class Run>
    void measure(Clock &clock, std::uint64_t key, Run run) {
        if (!clock.active) return run();
        clock.charge();
        const auto before = clock.ticks[vu1];
        run();
        // The shared clock already removes packet, transfer and draw work.
        clock.charge();
        add(key, clock.ticks[vu1] - before);
    }

    static void header(std::FILE *file) {
        std::fputs(",compiled_ms,overflow_calls,overflow_ms", file);
        for (unsigned i = 1; i <= shown; ++i)
            std::fprintf(file, ",key_%u,calls_%u,ms_%u", i, i, i);
    }

    // Called only at the end of the report, just before resetting the table.
    template<class Millis>
    void finish(std::FILE *file, unsigned samples, Millis ms) {
        std::partial_sort(rows, rows + shown, rows + capacity, [](const Row &a, const Row &b) {
            if (a.ticks != b.ticks) return a.ticks > b.ticks;
            if (a.calls != b.calls) return a.calls > b.calls;
            return a.key < b.key;
        });
        if (samples) std::fprintf(file, ",%.5f,%u,%.5f", ms(ticks), overflow.calls, ms(overflow.ticks));
        else std::fputs(",,0,", file);
        for (unsigned i = 0; i < shown; ++i) {
            const auto &row = rows[i];
            if (samples && row.calls)
                std::fprintf(file, ",%016llX,%u,%.5f", static_cast<unsigned long long>(row.key), row.calls, ms(row.ticks));
            else std::fputs(",,,", file);
        }
    }
};

} // namespace ps2::nx_timing
