// Included in ps2::gs::memo. Only the complete PAL conversion used by the
// game is allowed. All other state, clipping and aliasing stay on the CPU.
namespace pal {
constexpr unsigned input = 5120 * 256, input_bytes = 15 * 10 * 8192;
constexpr unsigned output_bytes = 8 * 10 * 8192, table_bytes = (2048+4096)*4;
static_assert(input + input_bytes <= kMemorySize && input == 2*output_bytes);
bool matches(const State &s) {
    if ((s.prim & 7) != 6 || raster::g_probe.on || recording) return false;
    const auto attr = (s.prmodecont & 1) ? s.prim : (s.prim & 7) | (s.prmode & ~7ull);
    const auto &c = s.ctx[0];
    const auto &a = s.queue[0], &b = s.queue[1];
    // Modulated bilinear RGBA, clamp on both axes, depth always passes
    // without writes. The two non-overlapping 640x512 targets alternate.
    return (attr & 2047) == 0x1e && s.scanmsk == 0 &&
        (c.frame == 0x0a0a0000 || c.frame == 0x0a0a0050) &&
        c.scissor == 0x1ff0000027f0000ull && c.xyoffset == 0x700800006c08ull &&
        c.tex0 == 0x6a8029400ull && c.tex1 == 0x80000000060ull && c.clamp == 5 &&
        c.zbuf == 0x13a00012cull && c.test == 0x3880a && !c.fba &&
        a.x == 27648 && a.y == 28672 && a.s == 0 && a.t == 0 &&
        b.x == 37888 && b.y == 36864 && b.s == .625f && b.t == .4375f && b.q == 1 &&
        b.r == 128 && b.g == 128 && b.b == 128 && b.a == 128;
}
unsigned destination(const State &s) { return (s.ctx[0].frame & 511) * 8192; }

#ifdef PS2_TEST_NX_PAL
using uint = unsigned;
uint offsets[2048+4096], src[input_bytes/4], dst[output_bytes/4], calls;
#include "pal_kernel.inc"
bool run(State &s) {
    std::memcpy(offsets,g_off32,sizeof(g_off32));
    std::memcpy(offsets+2048,g_off16s,sizeof(g_off16s));
    std::memcpy(src,g_memory+input,input_bytes);
    for (unsigned y=0;y<512;y++) for (unsigned x=0;x<320;x++) resolvePair(x,y);
    std::memcpy(g_memory+destination(s),dst,output_bytes);
    ++calls;
    return true;
}
#else
struct Engine {
    DkDevice device{};
    DkQueue queue{};
    DkCmdBuf cmd{};
    DkMemBlock code{}, commands{}, buffers{};
    DkShader shader{};
    DkCmdList list{};
    unsigned char *cpu{};
    unsigned char result[output_bytes];
    ~Engine() {
        if (queue) dkQueueDestroy(queue);
        if (cmd) dkCmdBufDestroy(cmd);
        if (commands) dkMemBlockDestroy(commands);
        if (buffers) dkMemBlockDestroy(buffers);
        if (code) dkMemBlockDestroy(code);
        if (device) dkDeviceDestroy(device);
    }
    DkMemBlock alloc(unsigned bytes, unsigned flags=0) {
        DkMemBlockMaker m;
        dkMemBlockMakerDefaults(&m,device,(bytes+4095u)&~4095u);
        m.flags |= flags;
        return dkMemBlockCreate(&m);
    }
    bool init() {
        DkDeviceMaker dm;
        dkDeviceMakerDefaults(&dm);
        dm.cbDebug=[](void*,const char *where,DkResult rc,const char *msg) {
            std::fprintf(stderr,"[pal] %.80s %d %.150s\n",where?where:"",int(rc),msg?msg:"");
        };
        if (!(device=dkDeviceCreate(&dm))) return false;
        DkQueueMaker qm;
        dkQueueMakerDefaults(&qm,device);
        if (!(queue=dkQueueCreate(&qm))) return false;
        DkCmdBufMaker cm;
        dkCmdBufMakerDefaults(&cm,device);
        if (!(cmd=dkCmdBufCreate(&cm))) return false;
        code=alloc(sizeof(pal_shader)+DK_SHADER_CODE_UNUSABLE_SIZE,DkMemBlockFlags_Code);
        commands=alloc(65536);
        buffers=alloc(input_bytes+table_bytes+output_bytes);
        if (!code || !commands || !buffers) return false;
        std::memcpy(dkMemBlockGetCpuAddr(code),pal_shader,sizeof(pal_shader));
        DkShaderMaker sm;
        dkShaderMakerDefaults(&sm,code,0);
        dkShaderInitialize(&shader,&sm);
        if (!dkShaderIsValid(&shader) || dkShaderGetStage(&shader)!=DkStage_Compute) return false;
        cpu=static_cast<unsigned char*>(dkMemBlockGetCpuAddr(buffers));
        const auto gpu=dkMemBlockGetGpuAddr(buffers);
        std::memcpy(cpu+input_bytes,g_off32,sizeof(g_off32));
        std::memcpy(cpu+input_bytes+sizeof(g_off32),g_off16s,sizeof(g_off16s));
        dkCmdBufAddMemory(cmd,commands,0,65536);
        const DkShader *stages[]={&shader};
        dkCmdBufBindShaders(cmd,DkStageFlag_Compute,stages,1);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,0,gpu,input_bytes);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,1,gpu+input_bytes,table_bytes);
        dkCmdBufBindStorageBuffer(cmd,DkStage_Compute,2,gpu+input_bytes+table_bytes,output_bytes);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache|DkInvalidateFlags_Shader);
        dkCmdBufDispatchCompute(cmd,40,64,1);
        dkCmdBufBarrier(cmd,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        return (list=dkCmdBufFinishList(cmd))!=0;
    }
    bool compute(unsigned char *out) {
        std::memcpy(cpu,g_memory+input,input_bytes);
        dkQueueSubmitCommands(queue,list);
        dkQueueWaitIdle(queue);
        if (dkQueueIsInErrorState(queue)) return false;
        std::memcpy(out,cpu+input_bytes+table_bytes,output_bytes);
        return true;
    }
};
static Engine engine;
static unsigned checked, accelerated, reported;
static std::uint64_t gpu_ticks, cpu_ticks, live_ticks;
static int disabled;
bool run(State &s) {
    if (disabled) return false;
    if (!engine.list && !engine.init()) { disabled=1; return false; }
    const auto start=armGetSystemTick();
    auto *dest=g_memory+destination(s);
    // Compare byte for byte before trusting the hardware. Time the entire
    // round trip including both copies, against the old cached draw.
    const bool check=checked < 8 + accelerated/128;
    if (!engine.compute(check ? engine.result : dest)) { disabled=2; return false; }
    const auto done=armGetSystemTick();
    if (!check) {
        live_ticks+=done-start;
        ++accelerated;
        if (switch_raster.measuring()) switch_raster.ticks+=done-start;
        return true;
    }
    software_draw(s,2);
    const auto finish=armGetSystemTick();
    if (std::memcmp(engine.result,dest,output_bytes)) { disabled=3; return true; }
    if (checked && checked<8) {
        gpu_ticks+=done-start;
        cpu_ticks+=finish-done;
    }
    if (++checked==8 && gpu_ticks>=cpu_ticks) disabled=4;
    return true;
}
void report() {
    const unsigned events=checked+accelerated+(disabled?1:0);
    if (!events || reported==events) return;
    if (auto *f=std::fopen(NX_LOGS "gpu-pal.csv",reported?"a":"w")) {
        if (!reported) std::fputs("checked,accelerated,disabled,gpu_ms,cpu_ms,live_ms\n",f);
        const double count=checked>1 ? std::min(checked-1,7u) : 1;
        std::fprintf(f,"%u,%u,%d,%.3f,%.3f,%.3f\n",checked,accelerated,disabled,
            armTicksToNs(gpu_ticks)/1e6/count,armTicksToNs(cpu_ticks)/1e6/count,
            armTicksToNs(live_ticks)/1e6/std::max(1u,accelerated));
        std::fclose(f);
        reported=events;
    }
}
#endif
} // namespace pal
