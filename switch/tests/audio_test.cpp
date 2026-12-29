#include "ps2/system.hpp"
#include <switch.h>
#include "../audio.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <deque>

using Sample = std::int16_t;
static std::function<void(const Sample *, std::size_t)> sink;
static std::deque<AudioOutBuffer *> playing, released;
static void *flushed;
static unsigned rate = 48000, starts, stops, exits;
static bool reject;

void ps2::set_audio_sink(std::function<void(const Sample *, std::size_t)> fn) {
    sink = std::move(fn);
}
Result audoutInitialize() { return 0; }
u32 audoutGetSampleRate() { return rate; }
Result audoutStartAudioOut() { ++starts; return 0; }
Result audoutStopAudioOut() { assert(!sink); ++stops; playing.clear(); return 0; }
void audoutExit() { ++exits; }
void armDCacheFlush(void *p, std::uint64_t bytes) {
    assert(bytes == 4096 && reinterpret_cast<std::uintptr_t>(p) % 4096 == 0);
    flushed = p;
}
Result audoutAppendAudioOutBuffer(AudioOutBuffer *b) {
    assert(b->buffer == flushed && b->data_size == 4096 && b->buffer_size == 4096);
    flushed = nullptr;
    for (auto *pending : playing) assert(pending != b);
    if (reject) return 1;
    playing.push_back(b);
    return 0;
}
Result audoutGetReleasedAudioOutBuffer(AudioOutBuffer **b, u32 *count) {
    *count = released.empty() ? 0 : 1;
    if (*count) { *b = released.front(); released.pop_front(); }
    return 0;
}

int main() {
    using namespace nxsim;
    start_audio();
    start_audio();
    assert(sink && starts == 1);
    std::array<Sample, 2048> data{};
    for (int i = 0; i < 2048; ++i) data[i] = i - 1024;
    // The SPU hands off 32 stereo frames at a time.
    for (unsigned i = 0; i < 32; ++i) {
        assert(playing.empty());
        sink(data.data() + i * 64, 32);
    }
    assert(playing.size() == 1);
    auto *first = playing.front();
    auto *samples = static_cast<Sample *>(first->buffer);
    for (unsigned i = 0; i < data.size(); ++i) assert(samples[i] == data[i]);
    data.fill(9);
    for (int i = 0; i < 3; ++i) sink(data.data(), 1024);
    sink(data.data(), 32);
    assert(playing.size() == 4 && dropped_audio_frames() == 32 && samples[0] == -1024);
    released.push_back(first);
    playing.pop_front();
    sink(data.data(), 1024);
    assert(playing.back() == first && samples[0] == 9 && dropped_audio_frames() == 32);
    stop_audio();
    stop_audio();
    assert(!sink && stops == 1 && exits == 1);
    rate = 44100;
    start_audio();
    assert(!sink && starts == 1 && exits == 2 && dropped_audio_frames() == 0);
    rate = 48000;
    start_audio();
    reject = true;
    sink(data.data(), 1024);
    assert(playing.empty() && dropped_audio_frames() == 1024);
    reject = false;
    sink(data.data(), 1024);
    assert(playing.size() == 1);
    stop_audio();
    assert(stops == 2 && exits == 3);
    std::puts("OK audio simulato, stereo, saturazione, rilascio, errori e riavvio");
}
