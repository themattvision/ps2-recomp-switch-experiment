// Host-only upper bound for a renderer with a persistent VRAM mirror.
// Both sides use the real software rasterizer. No GPU time is predicted.
// CLUT is in the recorded command state. Only VRAM traffic is modelled.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../scene_tiles.inc"

namespace page_probe {
constexpr unsigned size=4u<<20, page=8192;
alignas(64) std::uint8_t mirror[size];
struct Page { bool valid, used, dirty; };
std::array<Page,size/page> pages;
enum Reason { Read, Write, OverwriteInput, End };
struct Stats {
    unsigned mode=0, selected=0, submitted=0, pending=0, up=0, down=0, barriers[4]{};
    bool device=false, touched=false;
    std::vector<unsigned> runs;
} s;

void reset(unsigned mode) {
    pages.fill({});
    s={};
    s.mode=mode;
}

template<class State> void begin(const State &st,unsigned kind) {
    s.touched=false;
    s.device=nxsim::scene_pass(st,kind,s.mode);
    s.selected+=s.device;
}

void flush(std::uint8_t *cpu,Reason why) {
    if (!s.pending) return;
    ++s.barriers[why];
    s.runs.push_back(s.pending);
    s.pending=0;
    for (unsigned i=0;i<pages.size();++i) {
        auto &p=pages[i];
        if (p.dirty) {
            std::memcpy(cpu+i*page,mirror+i*page,page);
            ++s.down;
        }
        p.used=p.dirty=false;
    }
}

inline std::uint8_t *access(std::uint8_t *cpu,unsigned addr,bool write) {
    if (s.mode==4) return cpu+addr;
    const unsigned i=addr/page;
    auto &p=pages[i];
    if (!s.device) {
        // Preserve read-after-write, write-after-write and write-after-read.
        if (p.dirty) flush(cpu,write ? Write : Read);
        else if (p.used && write) flush(cpu,OverwriteInput);
        if (write) p.valid=false;
        return cpu+addr;
    }
    if (!s.touched) {
        s.touched=true;
        ++s.pending;
        ++s.submitted;
    }
    // Even the first write can be partial. Keep untouched neighbours.
    if (!p.valid) {
        std::memcpy(mirror+i*page,cpu+i*page,page);
        p.valid=true;
        ++s.up;
    }
    p.used=true;
    p.dirty|=write;
    return mirror+addr;
}

void header() {
    std::puts("families,selected,accessing_vram,batches,median,max,cpu_read,cpu_write,input_overwrite,frame_end,upload_bytes,download_bytes");
}
void report() {
    std::sort(s.runs.begin(),s.runs.end());
    std::printf("%u,%u,%u,%zu,%u,%u,%u,%u,%u,%u,%llu,%llu\n",
        s.mode,s.selected,s.submitted,s.runs.size(),s.runs.empty()?0:s.runs[s.runs.size()/2],
        s.runs.empty()?0:s.runs.back(),s.barriers[0],s.barriers[1],s.barriers[2],s.barriers[3],
        1ull*s.up*page,1ull*s.down*page);
}
}
