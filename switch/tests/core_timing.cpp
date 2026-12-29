#include "../../runtime/src/switch_timing.inc"
#include "../../runtime/src/switch_vu_profile.inc"
#include "../../runtime/include/ps2/raster_timing.hpp"

#include <cassert>
#include <cstdlib>
#include <string>

namespace {
using namespace ps2::nx_timing;
std::uint64_t now;
unsigned reads;
std::uint64_t counter() { ++reads; return now; }
using Clock = Timing<counter>;
using Scope = Clock::Scope;

void nested_packet() {
    Clock c;
    c.start(true);
    now += 1;
    {
        Scope dispatch(c, ee);
        now += 2;
        {
            Scope sync(c, iop);
            now += 3;
        }
        {
            Scope words(c, vif);
            now += 4;
            {
                Scope run(c, vu1);
                now += 5;
                {
                    Scope gif(c, packet);
                    now += 6;
                    // Same nested packet path and existing inclusive draw timer.
                    Scope held(c, packet);
                    now += 70;
                    c.draw_ticks += 70;
                    {
                        Scope image(c, transfer);
                        now += 7;
                    }
                    now += 8;
                }
                now += 9;
            }
        }
        Scope inline_vu(c, vu0);
        now += 10;
    }
    c.stop();
    assert(c.ticks[other] == 1 && c.ticks[ee] == 2 && c.ticks[iop] == 3);
    assert(c.ticks[vif] == 4 && c.ticks[vu1] == 5 + 9 && c.ticks[vu0] == 10);
    assert(c.ticks[packet] == 6 + 8 && c.ticks[transfer] == 7);
    assert(c.outside_draw_ticks() + c.draw_ticks == now);
}

void preempted_dispatch() {
    Clock c;
    ps2::RasterTiming raster;
    const auto initial_reads = reads;
    raster.phase = 1;
    c.start(raster.measuring());
    {
        Scope dispatch(c, ee);
        for (unsigned i = 0; i < 16; ++i) {
            Scope events(c, other);
            now += 20;
            c.stop();
            raster.finish_interval(20);
            now += 500;  // display and wait
            assert(reads == initial_reads);
            c.start(raster.measuring());
        }
        assert(c.active && c.current == ee);
        now += 23;
        {
            Scope events(c, other);
            now += 5;
            c.stop();
            raster.finish_interval(28);
            assert(c.ticks[ee] == 23 && c.ticks[other] == 5);
            assert(c.outside_draw_ticks() == raster.sampled_core_ms);
            c.clear_report();
            raster.clear_report();
            now += 900;
            c.start(raster.measuring());
        }
        assert(!c.active && c.current == ee && !c.outside_draw_ticks());
    }
    assert(c.current == other);
}

void multiple_samples() {
    Clock c;
    for (unsigned i = 0; i < 3; ++i) {
        c.start(true);
        now += 11;
        c.draw_ticks += 4;
        c.stop();
        now += 31;
    }
    assert(c.ticks[other] == 3 * (11 - 4) && c.draw_ticks == 3 * 4);
    c.clear_report();
    assert(!c.outside_draw_ticks() && !c.draw_ticks);
}

std::string program_report(VuPrograms &programs, unsigned samples) {
    char *data = nullptr;
    std::size_t length = 0;
    auto *file = open_memstream(&data, &length);
    assert(file);
    VuPrograms::header(file);
    std::fputc('\n', file);
    programs.finish(file, samples, [samples](std::uint64_t t) {
        assert(samples);
        return double(t) / samples;
    });
    std::fclose(file);
    std::string result(data, length);
    std::free(data);
    const auto line = result.find('\n');
    assert(line != std::string::npos);
    assert(std::count(result.begin(), result.begin() + line, ',') == 3 + 3 * VuPrograms::shown);
    auto row = result.substr(line + 1);
    assert(std::count(row.begin(), row.end(), ',') == 3 + 3 * VuPrograms::shown);
    return row;
}

void compiled_programs() {
    Clock c;
    VuPrograms programs;
    unsigned executions = 0;
    const auto initial_reads = reads;
    Scope run(c, vu1);
    c.start(false);
    programs.measure(c, 12, [&] { ++executions; now += 20; });
    assert(executions == 1 && reads == initial_reads && !programs.calls);
    assert(program_report(programs, 0) == ",,0," + std::string(3 * VuPrograms::shown, ','));
    for (unsigned i = 0; i < 2; ++i) {
        c.start(true);
        now += 2; // dispatch, outside the compiled function
        programs.measure(c, 0, [&] {
            ++executions;
            now += 7;
            {
                Scope gif(c, packet);
                now += 100;
                c.draw_ticks += 90;
                Scope upload(c, transfer);
                now += 20;
            }
            now += 4;
        });
        programs.measure(c, 256, [&] { ++executions; now += 5; });
        c.stop();
    }
    assert(executions == 5 && programs.calls == 4 && programs.ticks == 32);
    assert(c.ticks[vu1] == 36 && c.ticks[packet] == 20 && c.ticks[transfer] == 40);
    assert(program_report(programs, 2).starts_with(",16.00000,0,0.00000,0000000000000000,2,11.00000,0000000000000100,2,5.00000,"));
    programs = {};
    for (unsigned i = 0; i <= VuPrograms::capacity; ++i) programs.add(i, i);
    programs.add(0, 900);
    assert(programs.overflow.calls == 1 && programs.overflow.ticks == VuPrograms::capacity);
    program_report(programs, 1);
    assert(programs.rows[0].key == 0 && programs.rows[0].calls == 2);
    for (unsigned i = 1; i < VuPrograms::shown; ++i) assert(programs.rows[i].key == VuPrograms::capacity - i);
}
}

int main() {
    nested_packet();
    preempted_dispatch();
    multiple_samples();
    compiled_programs();
}
