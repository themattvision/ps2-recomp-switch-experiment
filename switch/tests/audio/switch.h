#pragma once
#include <cstdint>

using Result = std::uint32_t;
using u32 = std::uint32_t;
inline bool R_SUCCEEDED(Result r) { return r == 0; }
inline bool R_FAILED(Result r) { return r != 0; }
enum PcmFormat { PcmFormat_Int16 };
struct AudioOutBuffer {
    AudioOutBuffer *next;
    void *buffer;
    std::uint64_t buffer_size, data_size, data_offset;
};
Result audoutInitialize();
void audoutExit();
Result audoutStartAudioOut();
Result audoutStopAudioOut();
u32 audoutGetSampleRate();
inline u32 audoutGetChannelCount() { return 2; }
inline PcmFormat audoutGetPcmFormat() { return PcmFormat_Int16; }
Result audoutGetReleasedAudioOutBuffer(AudioOutBuffer **, u32 *);
Result audoutAppendAudioOutBuffer(AudioOutBuffer *);
void armDCacheFlush(void *, std::uint64_t);
