// Keep VRAM addressing and the pixel loop visible to the same optimiser.
// Avoid whole-program LTO over the generated game.
#ifdef NX_PAL_GPU
#include <deko3d.h>
#include "pal_shader.inc"
#endif
#ifdef NX_STQ_GPU
#include <cmath>
#include "stq_shader.inc"
#endif
#ifdef NX_SCENE_GPU
#include <map>
#include "scene_tiles.inc"
#include "scene_shader.inc"
#endif
#ifdef NX_WORLD_COMPARE
#include "map.hpp"
#include "world_renderer.hpp"
#endif
#include "../runtime/src/gs/gs.cpp"
#include "../runtime/src/gs/raster.cpp"
#ifdef NX_SCENE_GPU
namespace ps2::gs { namespace { namespace memo::scene {
#include "scene_gpu.inc"
} } }
#endif

namespace nxsim {
void flush_graphics() {
#ifdef NX_SCENE_GPU
    ps2::gs::memo::scene::flush();
#endif
#ifdef NX_STQ_GPU
    ps2::gs::memo::stq::flush();
#endif
#ifdef NX_WORLD_COMPARE
    ps2::gs::memo::scene::world_boundary();
#endif
}
void report_pal_gpu() {
#ifdef NX_SCENE_GPU
    ps2::gs::memo::scene::report();
#endif
#ifdef NX_PAL_GPU
    ps2::gs::memo::pal::report();
#endif
#ifdef NX_STQ_GPU
    ps2::gs::memo::stq::report();
#endif
}
}

#ifdef NX_EMULATOR_TEST
// Local, same-revision ARM64 fixture. This captures inputs to the software
// renderer, not an emulator save state. Never compiled into the console NRO.
namespace ps2::gs::trial {
static std::FILE *stream;
static std::size_t left;
static unsigned records;
static bool valid;
static std::uint32_t palette[512];
static void write_bytes(const void *src, std::size_t size) {
    if (!valid || size > left || std::fwrite(src, 1, size, stream) != size) valid=false;
    else left-=size;
}
template<class T> static void emit(const T &obj) { write_bytes(&obj, sizeof obj); }
void record(unsigned kind, const void *payload, std::size_t length) {
    if (!stream || !valid) return;
    const bool changed=!records || std::memcmp(palette,g_state.clut,sizeof palette);
    ++records;
    emit(kind | (changed ? 8u : 0u));
    write_bytes(&g_state,offsetof(State,clut));
    if (changed) {
        std::memcpy(palette,g_state.clut,sizeof palette);
        emit(palette);
    }
    if (kind == 4) {
        emit(g_transfer); emit(g_carried); emit(g_carry); emit(length);
        write_bytes(payload, length);
    }
}
void boundary(unsigned first, unsigned count, std::uint64_t frame) {
    if (!first || frame<first || frame>first+2ull*count || (frame-first)%2) return;
    nxsim::flush_graphics();
#ifdef NX_SCENE_GPU
    const auto &mixed=ps2::gs::memo::scene::live;
    std::fprintf(stderr,"[scene-gpu] %u %u %u %u %u\n",unsigned(frame),mixed.checked,
                 mixed.accelerated,mixed.small,mixed.disabled);
    // The direct-write test only needs the nine VRAM boundaries. Never
    // create a partial command stream that the full replay could consume.
    static bool snapshots=[] {
        auto *flag=std::fopen(NX_LOGS "solo-vram.txt","rb");
        if (!flag) return false;
        std::fclose(flag);
        return true;
    }();
    if (snapshots) {
        auto *f=std::fopen(NX_LOGS "limiti.vram",frame==first?"wb":"ab");
        if (f) {
            const auto written=std::fwrite(g_memory,1,sizeof(g_memory),f);
            if (std::fclose(f) || written!=sizeof(g_memory))
                std::fprintf(stderr,"[scene-gpu] scrittura incompleta\n");
        }
        return;
    }
#endif
    if (stream) {
        emit(0u); emit(g_memory);
        if (std::fclose(stream)) valid=false;
        stream=nullptr;
        std::fprintf(stderr,"[scena] %u operazioni, completa %u\n",records,unsigned(valid));
    }
    if (frame < first+2ull*count) {
        char path[96];
        if (count==1) std::snprintf(path,sizeof path,NX_LOGS "scena.gs");
        else std::snprintf(path,sizeof path,NX_LOGS "scena_%05u.gs",unsigned(frame));
        stream=std::fopen(path, "wb");
        if (!stream) return;
        static char buffer[256*1024];
        std::setvbuf(stream,buffer,_IOFBF,sizeof buffer);
        // Bound multi-frame fixtures as budgeted by mini_room.py. An
        // oversized sample is flagged incomplete and cannot pass verification.
        left=(count > 1 ? 40u : 96u)<<20;
        records=0;
        valid=true;
        emit(0x47533032u); emit(sizeof(State)); emit(sizeof(Transfer));
        emit(g_memory);
    }
}
}
#endif
