#include "audio.hpp"
#include "ps2/system.hpp"

#include <switch.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace nxsim {
namespace {
constexpr unsigned block_frames = 1024;
struct Block {
    alignas(4096) std::int16_t samples[block_frames * 2]{};
    AudioOutBuffer header{};
    bool submitted = false;
};
std::array<Block, 4> blocks{};
unsigned next = 0;
unsigned used = 0;
bool active = false;
std::uint64_t dropped_frames = 0;

void release_played() {
    AudioOutBuffer *released = nullptr;
    u32 count = 0;
    while (R_SUCCEEDED(audoutGetReleasedAudioOutBuffer(&released, &count)) && count) {
        for (auto &block : blocks) {
            if (&block.header == released) block.submitted = false;
        }
    }
}

void write_samples(const std::int16_t *samples, std::size_t frames) {
    while (frames) {
        auto &block = blocks[next];
        if (block.submitted) {
            release_played();
            if (block.submitted) {
                dropped_frames += frames;
                return;
            }
        }
        const unsigned take = std::min<std::size_t>(block_frames - used, frames);
        std::memcpy(block.samples + 2 * used, samples, take * 2 * sizeof(*samples));
        samples += 2 * take;
        used += take;
        frames -= take;
        if (used == block_frames) {
            armDCacheFlush(block.samples, sizeof(block.samples));
            block.submitted = R_SUCCEEDED(audoutAppendAudioOutBuffer(&block.header));
            if (!block.submitted) dropped_frames += block_frames;
            used = 0;
            next = (next + 1) % blocks.size();
        }
    }
}
} // namespace

std::uint64_t dropped_audio_frames() { return dropped_frames; }

void start_audio() {
    if (active) return;
    dropped_frames = 0;
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[audio] inizializzazione fallita (%#x)\n", rc);
        return;
    }
    if (audoutGetSampleRate() != 48000 || audoutGetChannelCount() != 2 || audoutGetPcmFormat() != PcmFormat_Int16) {
        std::fprintf(stderr, "[audio] formato di uscita non supportato\n");
        audoutExit();
        return;
    }
    next = used = 0;
    for (auto &block : blocks) {
        block.submitted = false;
        block.header = {};
        block.header.buffer = block.samples;
        block.header.buffer_size = sizeof(block.samples);
        block.header.data_size = sizeof(block.samples);
    }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) {
        std::fprintf(stderr, "[audio] avvio fallito (%#x)\n", rc);
        audoutExit();
        return;
    }
    active = true;
    ps2::set_audio_sink(write_samples);
}

void stop_audio() {
    if (!active) return;
    ps2::set_audio_sink({});
    audoutStopAudioOut();
    audoutExit();
    active = false;
    std::fprintf(stderr, "[audio] campioni stereo scartati %llu\n", static_cast<unsigned long long>(dropped_frames));
}
} // namespace nxsim
