// In validation mode compare every batch. The opt-in writeback path
// checks the first sixteen batches and resamples throughout play.
using uint=std::uint32_t;
#include "scene_batch.inc"
#ifdef NX_WORLD_COMPARE
#include "world_live.inc"
#include "world_compare.inc"
#endif

struct LiveScene : SceneBatch<LiveScene> {
    static constexpr unsigned atlas=8u<<20, linear=640*448*8, geom=linear+atlas;
    static constexpr unsigned lists=geom+Tiles::max_draws*36*4, tables=lists+(1u<<20);
    static constexpr unsigned bytes=tables+sizeof(g_off32)+sizeof(g_offz16s);
    stq::Engine engine;
    std::vector<uint> texels,indices;
    std::vector<float> triangles;
    std::vector<unsigned char> result;
    unsigned checked=0,disabled=0,small=0,unsupported=0,reported=0;
    unsigned mismatches=0,accelerated=0;
    std::uint64_t liveTicks=0, fallbackTicks=0;
    std::uint64_t gpuTicks=0, cpuTicks=0, accepted=0;

    // Measure complete groups only. Exclude cold initialisation as in the
    // guard, and keep the validation-only snapshot visible separately.
    std::array<std::uint64_t,5> times{}, total{};

    bool compute(bool verify) {
        const auto begin=armGetSystemTick();
        unsigned mask=0;
        bins.seal();
        if (!encode(bins,materials,draws,texels,triangles,indices,mask) || mask!=7 ||
            texels.size()*4>atlas || triangles.size()*4>lists-geom || indices.size()*4>tables-lists) {
            ++unsupported;
            return false;
        }
        if (!engine.list && !engine.init(scene_shader,sizeof(scene_shader),atlas,geom,lists,tables,bytes,linear,80)) {
            disabled=1; return false;
        }
        if (pal::disabled==2) { disabled=2; return false; }
        const auto encoded=armGetSystemTick();
        if (verify) {
            result.resize(stq::surface);
            std::memcpy(result.data(),g_memory+stq::start,stq::surface);
        }
        const auto copied=armGetSystemTick();
        Tiles::transfer<false>(engine.cpu,g_memory+stq::start,indices.data(),g_off32,g_offz16s);
        std::memcpy(engine.cpu+linear,texels.data(),texels.size()*4);
        std::memcpy(engine.cpu+geom,triangles.data(),triangles.size()*4);
        std::memcpy(engine.cpu+lists,indices.data(),indices.size()*4);
        const auto uploaded=armGetSystemTick();
        dkQueueSubmitCommands(pal::engine.queue,engine.list);
        dkQueueWaitIdle(pal::engine.queue);
        if (dkQueueIsInErrorState(pal::engine.queue)) { disabled=pal::disabled=2; return false; }
        const auto rendered=armGetSystemTick();
        Tiles::transfer<true>(engine.cpu,verify ? result.data() : g_memory+stq::start,
                              indices.data(),g_off32,g_offz16s);
        times={encoded-begin,copied-encoded,uploaded-copied,rendered-uploaded,armGetSystemTick()-rendered};
        return true;
    }

    void drain() {
        if (draws.empty()) return;
        const auto start=armGetSystemTick();
#ifdef NX_SCENE_WRITEBACK
        const bool verify=checked<16+accelerated/32;
#else
        const bool verify=true;
#endif
        bool dispatched=false;
        if (draws.size()<512) ++small;
        else if (!disabled) dispatched=compute(verify);
        const auto middle=armGetSystemTick();
        if (dispatched && !verify) {
            ++accelerated;
            accepted+=draws.size();
            liveTicks+=middle-start;
        } else for (const auto &d:draws) {
            auto &m=materials[d.mat];
            m.setup.clut=m.palette.data();
            raster::triangle(m.setup,d.v);
        }
        const auto end=armGetSystemTick();
        // Keep small and rejected batches separate from deliberate rechecks.
        // Include any failed preparation but not the cost of collecting draws.
        if (!dispatched) fallbackTicks+=end-start;
        if (dispatched && verify) {
            if (std::memcmp(result.data(),g_memory+stq::start,stq::surface)) {
                // Diagnostic runs retain the CPU output. Continue comparing
                // to identify repeatable boundaries without hiding the error.
                ++mismatches;
#ifdef NX_SCENE_WRITEBACK
                disabled=3;
#endif
#ifdef NX_EMULATOR_TEST
                if (mismatches<=5) diagnose();
#endif
            }
            else {
                ++checked;
                accepted+=draws.size();
                if (checked>1) {
                    for (unsigned j=0;j<total.size();++j) total[j]+=times[j];
                    gpuTicks+=middle-start;
                    cpuTicks+=end-middle;
                }
#ifndef NX_EMULATOR_TEST
                // Skip the cold initialisation. Keep the CPU on a loss.
                if (checked>=16 && gpuTicks>=cpuTicks) disabled=4;
#endif
            }
        }
        bins.clear();
        materials.clear();
        draws.clear();
    }

#ifdef NX_EMULATOR_TEST
    void diagnose() {
        auto *f=std::fopen(NX_LOGS "scene-diff.txt",mismatches==1?"w":"a");
        if (!f) return;
        unsigned bad=0,depths=0;
        for (unsigned y=0;y<448;++y) for (unsigned x=0;x<640;++x) {
            unsigned ci=((y/32)*10+x/64)*8192+g_off32[y&31][x&63];
            unsigned zi=640*448*4+((y/64)*10+x/64)*8192+g_offz16s[y&63][x&63];
            unsigned color,z=0;
            std::memcpy(&color,result.data()+ci,4); std::memcpy(&z,result.data()+zi,2);
            unsigned ref=read_pixel(PSMCT32,5120,10,x,y),rz=read_pixel(PSMZ16S,9600,10,x,y);
            if (color==ref && z==rz) continue;
            depths+=z!=rz;
            if (++bad>3) continue;
            std::fprintf(f,"xy %u %u colore %08x %08x z %u %u\n",x,y,color,ref,z,rz);
            unsigned tile=(y/8)*80+x/8;
            for (unsigned i=indices[tile];i<indices[tile+1];++i) {
                const auto *v=triangles.data()+indices[i];
                float a=((v[6]-x)*(v[13]-y)-(v[12]-x)*(v[7]-y))*v[18];
                float b=((v[12]-x)*(v[1]-y)-(v[0]-x)*(v[13]-y))*v[18];
                float c=1.f-a-b;
                if (a<0 || b<0 || c<0) continue;
                float q=v[5]*a+v[11]*b+v[17]*c;
                std::fprintf(f,"id %u pass %u lod %.8f q %.9f w %.9f %.9f %.9f\n",indices[i]/36,
                    unsigned(v[19]),std::log2(1.f/std::fabs(q))+v[35],q,a,b,c);
            }
        }
        std::fprintf(f,"gruppi OK %u triangoli %zu pixel diversi %u di cui profondita %u\n",checked,draws.size(),bad,depths);
        std::fclose(f);
    }
#endif
};
static LiveScene live;

void flush() { live.drain(); }
bool submit(const State &st,int n) {
#ifdef NX_WORLD_COMPARE
    observe_world(st,n);
#endif
    if (live.disabled || n!=3 || switch_raster.measuring() || recording ||
        raster::g_probe.on || trace::any()) { flush(); return false; }
    if (nxsim::scene_pass(st,n)) {
        stq::flush();
        if (live.submit(st)) return true;
    }
    flush();
    return false;
}

void report() {
    static bool started=false;
    auto &s=live;
    unsigned events=s.checked+s.small+s.unsupported+s.disabled+s.mismatches+s.accelerated;
    if (started && events==s.reported) return;
    if (auto *f=std::fopen(NX_LOGS "gpu-scene.csv",started?"a":"w")) {
        if (!started) std::fputs("checked,triangles,small,unsupported,disabled,mismatches,gpu_ms,cpu_ms,accelerated,live_ms,encode_ms,snapshot_ms,upload_ms,queue_ms,readback_ms,frame,fallback_ms\n",f);
        std::fprintf(f,"%u,%llu,%u,%u,%u,%u,%.3f,%.3f,%u,%.3f",s.checked,
            static_cast<unsigned long long>(s.accepted),s.small,s.unsupported,s.disabled,s.mismatches,
            armTicksToNs(s.gpuTicks)/1e6,armTicksToNs(s.cpuTicks)/1e6,s.accelerated,armTicksToNs(s.liveTicks)/1e6);
        for (auto ticks:s.total) std::fprintf(f,",%.3f",armTicksToNs(ticks)/1e6);
        std::fprintf(f,",%llu,%.3f\n",static_cast<unsigned long long>(ps2::frame_count()),
                     armTicksToNs(s.fallbackTicks)/1e6);
        const bool ok=!std::ferror(f);
        if (std::fclose(f)!=0 || !ok) return;
        started=true;
        s.reported=events;
    }
}
