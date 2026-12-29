#include "window.hpp"
#include "map.hpp"
#include "audio.hpp"
#include "game_files.hpp"
#include "ps2/raster_timing.hpp"
#include "ps2/system.hpp"
#include "../runtime/src/switch_timing.inc"

#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <vector>

int ps2_main(int argc, char **argv);
#if defined(NX_EMULATOR_TEST) && defined(NX_TRACE_DMA)
#include "ps2/memory.hpp"
static unsigned dma_counts[4]{};
struct Submission {
    unsigned ra;
    std::uint64_t primitives, ticks;
};
static Submission submissions[512];
static unsigned submission_count;
static bool trace_window;
void nx_dma_submit(unsigned pc, unsigned dst, unsigned value, unsigned sp) {
    if (!trace_window || !(value & 0x100)) {
        ps2::st32(dst, value);
        return;
    }
    constexpr unsigned sites[] = {0x2945B4, 0x2A22A8, 0x2A3384, 0x2A3458};
    for (unsigned i = 0; i < 4; ++i) {
        if (pc != sites[i]) continue;
        if (dst != (i == 3 ? 0x1000A000u : 0x10009000u)) {
            ps2::halt("Unexpected DMA register");
            return;
        }
        ++dma_counts[i];
        if (pc != 0x2A22A8) {
            ps2::st32(dst, value);
            return;
        }
        // The loop at 2A2200 can call other routines before the next packet.
        // Its saved return address survives those calls, unlike register 31.
        const unsigned ra = (sp <= ps2::kRamSize - 8 && !(sp & 7))
            ? ps2::load<std::uint32_t>(ps2::g_ram + sp) : 0;
        // Inclusive time inside the synchronous CHCR write. No I/O here.
        // Do not attribute deferred work or later GPU completion to this call.
        const auto before = ps2::primitives_drawn();
        const auto start = armGetSystemTick();
        ps2::st32(dst, value);
        const auto ticks = armGetSystemTick() - start;
        if (submission_count == std::size(submissions)) {
            ps2::halt("DMA trace overflow");
            return;
        }
        submissions[submission_count++] = {ra, ps2::primitives_drawn() - before, ticks};
        return;
    }
    ps2::halt("Unknown DMA probe");
}
#endif
namespace ps2::vu { void report_arm_vu(); }
#ifdef NX_EMULATOR_TEST
namespace ps2::gs::trial {
extern bool omit_draws;
void boundary(unsigned first, unsigned count, std::uint64_t frame);
}
#else
namespace ps2::vu { void write_switch_profile(); }
#endif
namespace nxsim { void flush_graphics(); void report_pal_gpu(); }
namespace ps2::gs {
double finish_draw_report(unsigned long long frame);
}

namespace {
// Keep the PAL scanout at native resolution. The Switch display layer
// scales it to the screen, including when docked.
constexpr unsigned width = 640;
constexpr unsigned height = 512;
constexpr const char *folder = "sdmc:/switch/FuoriTutti";
using Clock = std::chrono::steady_clock;
#ifdef NX_EMULATOR_TEST
#include "tests/mini_pace.inc"
#endif

Framebuffer framebuffer{};
bool framebuffer_open = false;
std::vector<std::uint32_t> pixels;
std::vector<std::uint32_t> previous, scaled;
std::array<unsigned, width> x_source{};
unsigned previous_source_width = 0;
unsigned previous_target_width = 0;
std::atomic<bool> closing{false};

bool present() {
    unsigned src_width = 0, src_height = 0;
    const bool picture = ps2::display_frame(pixels, src_width, src_height) && src_width && src_height;
    const unsigned target = ps2::g_options.widescreen ? width : width * 3 / 4;
    const unsigned margin = (width - target) / 2;
    const bool native = picture && target == width && src_width == width && src_height == height;
    auto &output = native ? pixels : scaled;
    if (!native) output.resize(width * height);
    if (!native && picture && (previous_source_width != src_width || previous_target_width != target)) {
        for (unsigned x = 0; x < target; ++x) x_source[x] = x * src_width / target;
        previous_source_width = src_width;
        previous_target_width = target;
    }
    for (unsigned y = 0; !native && y < height; ++y) {
        auto *row = output.data() + y * width;
        if (!picture) {
            std::fill_n(row, width, 0xff000000u);
            continue;
        }
        const unsigned sy = y * src_height / height;
        if (y && sy == (y - 1) * src_height / height) {
            std::memcpy(row, row - width, width * sizeof(*row));
            continue;
        }
        const auto *src = pixels.data() + sy * src_width;
        std::fill_n(row, margin, 0xff000000u);
        if (target == src_width) std::memcpy(row + margin, src, target * sizeof(*src));
        else for (unsigned x = 0; x < target; ++x) row[margin + x] = src[x_source[x]];
        std::fill_n(row + margin + target, margin, 0xff000000u);
    }
#ifdef NX_EMULATOR_TEST
    mini_capture(ps2::frame_count(), output, true);
#endif
    if (picture) nxsim::overlay(output.data(), width, height, width);
#ifdef NX_EMULATOR_TEST
    mini_capture(ps2::frame_count(), output, false);
#endif
    // Include button feedback in the comparison. Keep polling and emulating
    // on identical frames, refreshing periodically even on a static screen.
    if (ps2::frame_count() % 25 && output == previous) return false;
    u32 stride_bytes = 0;
    auto *dst = static_cast<u32 *>(framebufferBegin(&framebuffer, &stride_bytes));
    if (!dst || stride_bytes < width * sizeof(*dst)) {
        if (dst) framebufferEnd(&framebuffer);
        ps2::halt("framebuffer non disponibile");
        return false;
    }
    if (stride_bytes == width * sizeof(*dst))
        std::memcpy(dst, output.data(), width * height * sizeof(*dst));
    else for (unsigned y = 0; y < height; ++y)
        std::memcpy(dst + y * (stride_bytes / sizeof(*dst)), output.data() + y * width, width * sizeof(*dst));
    framebufferEnd(&framebuffer);
    previous.swap(output);
    return picture;
}

void close_devices() {
    nxsim::stop_audio();
    if (framebuffer_open) {
        framebufferClose(&framebuffer);
        framebuffer_open = false;
    }
}

struct Launch {
    std::vector<std::string> arguments;
    int result = 1;
    std::atomic<bool> done{false};
};

void launch(void *context) {
    auto &run = *static_cast<Launch *>(context);
    std::vector<char *> argv;
    for (auto &arg : run.arguments) argv.push_back(arg.data());
    argv.push_back(nullptr);
    run.result = ps2_main(static_cast<int>(run.arguments.size()), argv.data());
    close_devices();
    std::fprintf(stderr, "[switch] uscita %d\n", run.result);
    run.done.store(true);
}

void show_error(const char *message) {
    consoleInit(nullptr);
    std::printf("%s\n\nPremi + per tornare al menu.\n", message);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}
} // namespace

bool open_window(bool) {
    const Result rc = framebufferCreate(&framebuffer, nwindowGetDefault(), width, height, PIXEL_FORMAT_RGBA_8888, 2);
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[switch] framebuffer non disponibile (%#x)\n", rc);
        return false;
    }
    framebuffer_open = true;
    if (R_FAILED(framebufferMakeLinear(&framebuffer))) {
        close_devices();
        return false;
    }
    nxsim::init_input();
    nxsim::start_audio();
    return true;
}

#ifdef NX_EMULATOR_TEST
namespace nxsim {
std::uint64_t mini_buttons() {
    const auto frame = ps2::frame_count();
    std::uint64_t held = 0;
    for (const auto &p : mini_pad)
        if (frame >= p.first && frame - p.first < p.duration) held |= p.key;
    return held;
}
}
#endif
void poll_input() { nxsim::poll(); }
void while_window_answers(const std::function<void()> &work) { work(); }

int run_window(const std::function<int()> &emulate) {
    ps2::init_graphics();
    auto &raster = ps2::switch_raster;
    raster = {};
    auto &timing = ps2::nx_timing::core;
    timing = {};
#ifdef NX_EMULATOR_TEST
    // Counter reads in a guest can trap to the hypervisor. Per-triangle
    // profiling otherwise distorts both calibration and comparison.
    raster.phase = 1;
#endif
    auto report_at = Clock::now();
    auto deadline = report_at;
    auto resumed = report_at;
    double core_ms = 0, display_ms = 0, worst_ms = 0;
    unsigned over_budget = 0;
    unsigned blanks = 0, pictures = 0;
    auto last_drops = nxsim::dropped_audio_frames();
    ps2::g_options.on_vblank = [&] {
        if (closing.load()) {
            ps2::halt("window closed");
            return;
        }
        const auto period = std::chrono::nanoseconds(ps2::g_options.pal ? 20000000 : 16683333);
        nxsim::flush_graphics();
        timing.stop();
        const auto start_display = Clock::now();
        if (present()) ++pictures;
        ++blanks;
        const auto now = Clock::now();
        using Millis = std::chrono::duration<double, std::milli>;
        const double work_ms = Millis(start_display - resumed).count();
        core_ms += work_ms;
        raster.finish_interval(work_ms);
#ifdef NX_EMULATOR_TEST
        raster.phase = 1;
#endif
        display_ms += Millis(now - start_display).count();
        worst_ms = std::max(worst_ms, Millis(now - resumed).count());
        if (now - resumed > period) ++over_budget;
        const double seconds = std::chrono::duration<double>(now - report_at).count();
        if (seconds >= 5.0) {
            const auto drops = nxsim::dropped_audio_frames();
            const auto frame = static_cast<unsigned long long>(ps2::frame_count());
            const double lost_ms = (drops - last_drops) / 48.0;
            const double draw_ms = armTicksToNs(raster.ticks) / 1e6;
            const double inclusive_ms = ps2::gs::finish_draw_report(frame);
            const double outside_ms = armTicksToNs(timing.outside_draw_ticks()) / 1e6;
            // Copie riuscite e vblank non misurano il numero di immagini uniche del gioco.
            std::fprintf(stderr, "[switch] frame %llu, %.1f vblank/s, %u copie su %u, "
                         "gioco con raster software %.2f ms, presentazione %.2f ms, massimo %.2f ms, oltre budget %u, "
                         "audio perso %.2f ms\n",
                         frame, blanks / seconds, pictures, blanks,
                         core_ms / blanks, display_ms / blanks, worst_ms, over_budget, lost_ms);
            last_drops = drops;
            if (raster.samples) {
                std::fprintf(stderr, "[switch] campione di %u intervalli, raster %.2f ms, resto del gioco %.2f ms\n",
                             raster.samples, draw_ms / raster.samples,
                             (raster.sampled_core_ms - draw_ms) / raster.samples);
            }
            // The SD service can deny reads from another process while a writer
            // is open. Close each sample and bound the file to 60 reports.
            static unsigned reports = 0;
            if (auto *stats = std::fopen(NX_LOGS "tempi.csv", reports ? "a" : "w")) {
                if (!reports) std::fputs("frame,seconds,vblank_s,copies,intervals,core_ms,display_ms,peak_ms,late,audio_lost_ms,samples,"
                                         "raster_ms,other_ms,cache_ms,outside_draw_ms,transfer_ms,gs_packet_ms,vu0_ms,vu1_ms,"
                                         "vif_ms,ee_ms,iop_ms,unclassified_ms\n", stats);
                std::fprintf(stats, "%llu,%.3f,%.2f,%u,%u,%.3f,%.3f,%.3f,%u,%.2f,%u,",
                             frame, seconds, blanks / seconds, pictures, blanks, core_ms / blanks,
                             display_ms / blanks, worst_ms, over_budget, lost_ms, raster.samples);
                if (raster.samples)
                    std::fprintf(stats, "%.3f,%.3f,%.3f,%.3f", draw_ms / raster.samples,
                                 (raster.sampled_core_ms - draw_ms) / raster.samples,
                                 (inclusive_ms - draw_ms) / raster.samples,
                                 outside_ms / raster.samples);
                else std::fputs(",,,", stats);
                // These exclusive columns partition outside_draw_ms. Its
                // independent wall-clock check is other_ms minus cache_ms.
                using namespace ps2::nx_timing;
                for (const auto part : {transfer, packet, vu0, vu1, vif, ee, iop, other}) {
                    std::fputc(',', stats);
                    if (raster.samples) std::fprintf(stats, "%.3f", armTicksToNs(timing.ticks[part]) / 1e6 / raster.samples);
                }
                std::fputc('\n', stats);
                std::fclose(stats);
                reports = (reports + 1) % 60;
            }
            nxsim::report_pal_gpu();
            ps2::vu::report_arm_vu();
#ifndef NX_EMULATOR_TEST
            ps2::vu::write_switch_profile();
#endif
            raster.clear_report();
            timing.clear_report();
            core_ms = display_ms = worst_ms = 0;
            over_budget = 0;
            report_at = now;
            blanks = pictures = 0;
        }
#ifdef NX_EMULATOR_TEST
        const auto paced = mini_pace(resumed, start_display, now, ps2::frame_count());
        ps2::gs::trial::boundary(mini_sample, mini_count, ps2::frame_count());
        mini_diagnostic(ps2::frame_count());
#ifdef NX_TRACE_DMA
        const auto frame = ps2::frame_count();
        if (trace_window) {
            std::fprintf(stderr, "[dma-sites] %u %u %u %u %u\n", unsigned(frame),
                         dma_counts[0], dma_counts[1], dma_counts[2], dma_counts[3]);
            for (unsigned j = 0; j < submission_count; ++j) {
                const auto &s = submissions[j];
                std::fprintf(stderr, "[dma-call] %u %u %llu %llu\n", unsigned(frame), s.ra,
                             static_cast<unsigned long long>(s.primitives),
                             static_cast<unsigned long long>(armTicksToNs(s.ticks)));
            }
        }
        trace_window = mini_sample && frame >= mini_sample && frame < mini_sample + 2 * mini_count;
        submission_count = 0;
        for (auto &count : dma_counts) count = 0;
#endif
        deadline += period;
        const auto after_work = std::max(paced, Clock::now());
        if (deadline > after_work) {
            svcSleepThread(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - after_work).count());
        } else if (after_work - deadline > period) deadline = after_work;
#else
        deadline += period;
        if (deadline > now) svcSleepThread(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count());
        else if (now - deadline > period) deadline = now;
#endif
        resumed = Clock::now();
        timing.start(raster.measuring());
    };
    resumed = Clock::now();
    timing.start(raster.measuring());
    const int result = emulate();
    ps2::vu::report_arm_vu();
    nxsim::flush_graphics();
    nxsim::report_pal_gpu();
    timing.stop();
#ifdef NX_EMULATOR_TEST
    mini_save_images();
#endif
    ps2::g_options.on_vblank = {};
    return result;
}

int main(int argc, char **argv) {
    const auto applet = appletGetAppletType();
    if (applet != AppletType_Application && applet != AppletType_SystemApplication) {
        show_error("Apri hbmenu tenendo premuto R mentre avvii un gioco, poi avvia Fuori Tutti.");
        return 1;
    }
    const std::string dir = folder;
#ifdef NX_WORLD_COMPARE
    // Keep diagnostic launches away from the user's memory card and quick saves.
    const std::string session = "sdmc:/switch/ProvaMondo";
    const std::string card = session + "/prova.ps2";
#else
    const std::string &session = dir;
    const std::string card = dir + "/sims-switch.ps2";
#endif
    mkdir(session.c_str(), 0777);
    if (!std::freopen((session + "/switch.log").c_str(), "w", stderr)) {
        show_error("Impossibile scrivere nella cartella /switch/FuoriTutti della scheda SD.");
        return 1;
    }
    setvbuf(stderr, nullptr, _IOLBF, 0);
    setenv("PS2_NO_LOG_COPY", "1", 1);
    std::fprintf(stderr, "[switch] tipo applet %u\n", static_cast<unsigned>(appletGetAppletType()));
    if (const char *problem = nxsim::check_game_files(dir)) {
        std::fprintf(stderr, "[switch] %s\n", problem);
        show_error(problem);
        return 1;
    }
    Launch run;
    run.arguments = {"ps2run", dir + "/SLES_520.47", "--window", "--widescreen", "--disc", dir + "/sims.iso",
                     "--game-dir", session, "--quick-dir", session, "--memcard", card,
                     "--no-record", "--patches", dir + "/patches.txt", "--language", "it"};
#ifndef NX_WORLD_COMPARE
    for (int i = 1; i < argc; ++i) run.arguments.emplace_back(argv[i]);
#endif
#ifdef NX_EMULATOR_TEST
    mini_options(run.arguments, dir);
#endif
    // Translated calls nest on the native stack. Give them room independently of the loader's main stack.
    Thread emulation{};
    Result rc = threadCreate(&emulation, launch, &run, nullptr, 8 * 1024 * 1024, 0x2c, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&emulation);
        if (R_SUCCEEDED(rc)) {
            while (!run.done.load()) {
                if (!closing.load() && !appletMainLoop()) closing.store(true);
                svcSleepThread(16000000);
            }
            threadWaitForExit(&emulation);
        }
        threadClose(&emulation);
    }
    if (R_FAILED(rc)) std::fprintf(stderr, "[switch] avvio del thread fallito (%#x)\n", rc);
    if (run.result && !closing.load()) show_error("Avvio interrotto. Trovi i dettagli in /switch/FuoriTutti/switch.log.");
    return run.result;
}
