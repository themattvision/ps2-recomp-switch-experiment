#pragma once

#include <cstdint>

namespace nxsim {
void start_audio();
void stop_audio();
std::uint64_t dropped_audio_frames();
}
