// One ordered strip batch on the single-threaded Switch path. Never expose
// the GPU's private copy until the initial byte checks and cost test pass.
namespace stq {
#include "stq_pack.inc"
constexpr unsigned capacity=512, tiles=80*56, max_words=65536;
constexpr unsigned start=5120*256, surface=640*448*6, texture=256*256*4;
constexpr unsigned geom=surface+texture, lists=geom+capacity*19*4;
constexpr unsigned tables=lists+max_words*4, bytes=tables+sizeof(g_off32)+sizeof(g_offz16s);
static_assert(start+640*448*4==9600*256 && start+surface==11840*256 &&
              start+surface+texture<=kMemorySize && !(lists%256));

struct Engine {
    DkCmdBuf cmd{};
    DkMemBlock code{}, commands{}, buffers{};
    DkShader shader{};
    DkCmdList list{};
    unsigned char *cpu{};
    ~Engine() {
        if (cmd) dkCmdBufDestroy(cmd);
        if (commands) dkMemBlockDestroy(commands);
        if (buffers) dkMemBlockDestroy(buffers);
        if (code) dkMemBlockDestroy(code);
    }
    bool init(const unsigned char *program=stq_shader, unsigned programSize=sizeof(stq_shader),
              unsigned texture=stq::texture, unsigned geom=stq::geom, unsigned lists=stq::lists,
              unsigned tables=stq::tables, unsigned bytes=stq::bytes,
              unsigned surface=stq::surface, unsigned groupsX=40) {
        auto &base=pal::engine;
        if (pal::disabled==1 || pal::disabled==2) return false;
        if (!base.list && !base.init()) { pal::disabled=1; return false; }
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm,base.device);
        if (!(cmd=dkCmdBufCreate(&cm))) return false;
        code=base.alloc(programSize+DK_SHADER_CODE_UNUSABLE_SIZE,DkMemBlockFlags_Code);
        commands=base.alloc(65536);
        buffers=base.alloc(bytes);
        if (!code || !commands || !buffers) return false;
        std::memcpy(dkMemBlockGetCpuAddr(code),program,programSize);
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm,code,0);
        dkShaderInitialize(&shader,&sm);
        if (!dkShaderIsValid(&shader) || dkShaderGetStage(&shader)!=DkStage_Compute) return false;
        cpu=static_cast<unsigned char*>(dkMemBlockGetCpuAddr(buffers));
        auto gpu=dkMemBlockGetGpuAddr(buffers);
        std::memcpy(cpu+tables,g_off32,sizeof(g_off32));
        std::memcpy(cpu+tables+sizeof(g_off32),g_offz16s,sizeof(g_offz16s));
        dkCmdBufAddMemory(cmd,commands,0,65536);
        const DkShader *stages[]={&shader};
        dkCmdBufBindShaders(cmd,DkStageFlag_Compute,stages,1);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,0,gpu+surface,texture);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,1,gpu+geom,lists-geom);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,2,gpu+lists,tables-lists);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,3,gpu,surface);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,4,gpu+tables,bytes-tables);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache|DkInvalidateFlags_Shader);
        dkCmdBufDispatchCompute(cmd,groupsX,56,1);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        return (list=dkCmdBufFinishList(cmd))!=0;
    }
};
static Engine engine;
static State state;
static Vertex vertices[capacity][3];
static unsigned count,checked,accelerated,skipped,reported,disabled;
static packing::Rejections miss;
static std::uint64_t gpu_ticks,cpu_ticks,live_ticks,fallback_ticks;
static unsigned char reference[surface];
static float coords[capacity*19];
static packing::Bounds boxes[capacity];
static unsigned bins[max_words],cursor[tiles];

bool compute(unsigned n, unsigned char *dest) {
    // Prefix sums, then a second pass in primitive order. Nothing is sent
    // until capacity is known. Small and overflow batches stay on the CPU.
    unsigned visible=0, words=tiles+1;
    std::memset(cursor,0,sizeof cursor);
    for (unsigned i=0;i<n;++i) {
        auto &box=boxes[visible];
        if (!packing::pack(vertices[i],coords+19*visible,box)) continue;
        words+=(box.r-box.l+1)*(box.b-box.t+1);
        if (words>max_words) return false;
        for (int y=box.t;y<=box.b;++y) for (int x=box.l;x<=box.r;++x) ++cursor[y*80+x];
        ++visible;
    }
    if (words<tiles+1+4096) return false;
    unsigned pos=tiles+1;
    for (unsigned i=0;i<tiles;++i) {
        const unsigned length=cursor[i];
        bins[i]=cursor[i]=pos;
        pos+=length;
    }
    bins[tiles]=pos;
    for (unsigned i=0;i<visible;++i) {
        const auto &box=boxes[i];
        for (int y=box.t;y<=box.b;++y) for (int x=box.l;x<=box.r;++x)
            bins[cursor[y*80+x]++]=19*i;
    }
    if (!engine.list && !engine.init()) { disabled=1; return false; }
    if (pal::disabled==2) { disabled=2; return false; }
    std::memcpy(engine.cpu,g_memory+start,surface+texture);
    std::memcpy(engine.cpu+geom,coords,visible*19*4);
    std::memcpy(engine.cpu+lists,bins,words*4);
    const auto queue=pal::engine.queue;
    dkQueueSubmitCommands(queue,engine.list);
    dkQueueWaitIdle(queue);
    if (dkQueueIsInErrorState(queue)) { disabled=pal::disabled=2; return false; }
    std::memcpy(dest,engine.cpu,surface);
    return true;
}

void software(unsigned n) {
    for (unsigned i=0;i<n;++i) {
        std::memcpy(state.queue,vertices[i],sizeof state.queue);
        software_draw(state,3);
    }
}
void finish() {
    const unsigned n=count;
    count=0;
    const auto begin=armGetSystemTick();
    bool verify=checked<8+accelerated/64;
    if (n<128 || !compute(n,verify ? reference : g_memory+start)) {
        ++skipped;
        software(n);
        fallback_ticks+=armGetSystemTick()-begin;
        return;
    }
    const auto done=armGetSystemTick();
    if (!verify) {
        live_ticks+=done-begin;
        ++accelerated;
        return;
    }
    software(n);
    const auto end=armGetSystemTick();
    if (std::memcmp(reference,g_memory+start,surface)) { disabled=3; return; }
    if (checked && checked<8) {
        gpu_ticks+=done-begin;
        cpu_ticks+=end-done;
    }
    ++checked;
#ifndef NX_EMULATOR_TEST
    // Emulated GPU timings are not representative of the OLED. The test
    // build exercises actual writeback after validation even if slower.
    if (checked==8 && gpu_ticks>=cpu_ticks) disabled=4;
#endif
}
inline void flush() {
    if (count) finish();
}
bool submit(const State &s,int n) {
    // Profile intervals deliberately retain immediate software execution
    // so the group timer never attributes a deferred batch to the next draw.
    if (!disabled && n==3 && !switch_raster.measuring() && !recording &&
        !raster::g_probe.on && packing::matches(s,n,&miss) && !trace::any()) {
        if (count==capacity) flush();
        if (!disabled) {
            if (!count) state=s;
            std::memcpy(vertices[count++],s.queue,sizeof s.queue);
            return true;
        }
    }
    flush();
    return false;
}
void report() {
    static bool started=false;
    const auto events=checked+accelerated+skipped+miss.total()+disabled;
    if (started && reported==events) return;
    if (auto *f=std::fopen(NX_LOGS "gpu-stq.csv",started?"a":"w")) {
        if (!started) std::fputs("checked,accelerated,skipped,disabled,gpu_ms,cpu_ms,live_ms,state,texture,filter,vertex,frame,fallback_ms,live_total_ms\n",f);
        const auto samples=checked>1 ? std::min(checked-1,7u) : 1u;
        std::fprintf(f,"%u,%u,%u,%u,%.3f,%.3f,%.3f,%u,%u,%u,%u,%llu,%.3f,%.3f\n",checked,accelerated,skipped,disabled,
            armTicksToNs(gpu_ticks)/1e6/samples,armTicksToNs(cpu_ticks)/1e6/samples,
            armTicksToNs(live_ticks)/1e6/std::max(1u,accelerated),
            miss.state,miss.texture,miss.filter,miss.vertex,
            static_cast<unsigned long long>(ps2::frame_count()),
            armTicksToNs(fallback_ticks)/1e6,armTicksToNs(live_ticks)/1e6);
        const bool ok=!std::ferror(f);
        if (std::fclose(f)!=0 || !ok) return;
        started=true;
        reported=events;
    }
}
} // namespace stq
