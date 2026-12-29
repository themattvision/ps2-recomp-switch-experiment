// One offscreen comparison in life mode. Never replace the game's color,
// depth or scanout with the candidate until all passes have been verified.
static WorldCapture capture;
static bool watching=false, completed=false;
static unsigned rejected=0, attempts=0, steady=0;
// Entering life mode crossfades from the logo. A comparison taken there
// measures the logo, so wait for this many consecutive life boundaries.
constexpr unsigned settle=64;
// Attributes, targets and tests of refused triangles, to extend coverage.
static std::map<std::array<std::uint64_t,8>,unsigned> refused;
static std::uint64_t captureTicks=0;

void invalidate_world() {
    if (watching) capture.invalidate();
}

void observe_world(const State &st,int n) {
    if (!watching) return;
    const auto attr=(st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull);
    if (st.ctx[(attr>>9)&1].frame!=0xa00a0) capture.invalidate();
    if (n==3) {
        const auto start=armGetSystemTick();
        const bool taken=capture.append(st,n);
        captureTicks+=armGetSystemTick()-start;
        if (!taken) {
            ++rejected;
            const auto &c=st.ctx[(attr>>9)&1];
            // tex0 keeps formats and function, plus whether it reads a render surface.
            ++refused[{attr,c.frame,c.zbuf,c.scissor,c.test,c.alpha,c.clamp&15,
                       (c.tex0&0x0078001c03f00000ull)|((c.tex0&0x3fff)<11840)}];
        }
    }
}

void world_boundary() {
    if (completed) return;
    const bool life=nxsim::screen().scene==1;
    steady=life ? steady+1 : 0;
    const auto &w=capture.world;
    if (watching && life && !w.vertices.empty()) {
        completed=true;
        auto *log=std::fopen("sdmc:/switch/ProvaMondo/live.txt","wx");
        if (log) {
            std::fprintf(log,"triangles %zu rejected %u batches %zu materials %zu texels %zu\n",
                w.vertices.size()/3,rejected,w.batches.size(),w.materials.size(),w.pixels.size());
            std::fprintf(log,"capture_ms %.3f\n",armTicksToNs(captureTicks)/1e6);
            for (const auto &[k,count]:refused)
                std::fprintf(log,"refused %u prim %llx frame %llx zbuf %llx scissor %llx test %llx alpha %llx clamp %llx tex %llx\n",
                    count,(unsigned long long)k[0],(unsigned long long)k[1],(unsigned long long)k[2],(unsigned long long)k[3],
                    (unsigned long long)k[4],(unsigned long long)k[5],(unsigned long long)k[6],(unsigned long long)k[7]);
            std::fflush(log);
            nxsim::worldgpu::Renderer renderer;
            if (pal::engine.device && pal::engine.queue) {
                renderer.device=pal::engine.device;
                renderer.queue=pal::engine.queue;
            }
            std::vector<std::uint32_t> frame;
            const auto start=armGetSystemTick();
            const int rc=renderer.run(log,w,&frame);
            std::fprintf(log,"render_total_ms %.3f result %d\n",armTicksToNs(armGetSystemTick()-start)/1e6,rc);
            if (!rc) {
                std::vector<std::uint32_t> reference(frame.size());
                unsigned different=0;
                for (unsigned y=0;y<448;++y) for (unsigned x=0;x<640;++x) {
                    const unsigned i=y*640+x;
                    reference[i]=read_pixel(PSMCT32,5120,10,x,y);
                    different+=((frame[i]^reference[i])&0xffffffu)!=0;
                }
                // The reference also includes sprites and HUD. Record rather
                // than mask those differences, so missing areas remain visible.
                std::fprintf(log,"different_rgb %u of %zu\n",different,frame.size());
                auto save=[&](const char *name,const auto &pixels) {
                    auto *f=std::fopen(name,"wbx");
                    if (!f) return false;
                    const auto n=std::fwrite(pixels.data(),4,pixels.size(),f);
                    return std::fclose(f)==0 && n==pixels.size();
                };
                const bool gpu=save("sdmc:/switch/ProvaMondo/live.rgba",frame);
                const bool gs=save("sdmc:/switch/ProvaMondo/reference.rgba",reference);
                std::fprintf(log,"saved %d %d\n",gpu,gs);
            }
            std::fclose(log);
        }
    }
    if (watching && ++attempts>=120) completed=true;
    watching=life && steady>=settle && !completed;
    rejected=0;
    refused.clear();
    captureTicks=0;
    if (completed) capture=WorldCapture{};
    else capture.reset();
}
