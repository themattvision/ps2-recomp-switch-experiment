// Included inside ps2::vu. Dry runs use the same VM state as the actual
// call but must never send a second packet or enter the interpreter.
namespace nxarm {
struct ProgramCheck {
    std::uint64_t key;
    ProgramFn fast;
    ProgramFn original{};
    unsigned calls{},checked{},sent{},mismatches{};
};
static ProgramCheck programs[]={
    {0xF408BCBF8FDC72D0ull,armgen::vu1_F408BCBF8FDC72D0},
    {0xF7F5A8D582C68659ull,armgen::vu1_F7F5A8D582C68659},
    {0xCD6795C4DB50CF5Dull,armgen::vu1_CD6795C4DB50CF5D},
    {0x493CB7353C8E745Cull,armgen::vu1_493CB7353C8E745C},
    {0x1714C49AC2602BB8ull,armgen::vu1_1714C49AC2602BB8},
};
struct Kick {
    std::uint32_t address;
    std::uint8_t data[16384];
};
static Kick kicks[8];
static unsigned written,read;
static bool comparing,diverged;
inline void observe(std::uint32_t address) {
    if (!comparing) return;
    if (g_reference_dry) {
        if (written==std::size(kicks)) { diverged=true; return; }
        auto &k=kicks[written++];
        k.address=address;
        std::memcpy(k.data,g_vu1_mem,sizeof k.data);
    } else {
        if (read>=written) { diverged=true; return; }
        const auto &k=kicks[read++];
        if (k.address!=address || std::memcmp(k.data,g_vu1_mem,sizeof k.data)) diverged=true;
    }
}
template<unsigned Index> void dispatch(Vu0Regs &r,std::uint8_t *mem) {
    auto &p=programs[Index];
    if (p.mismatches || g_reference_dry || g_capture || g_kick_log || &r!=&g_vu1 || mem!=g_vu1_mem)
        return p.original(r,mem);
    ++p.calls;
#ifdef NX_ARM_CHECK
    constexpr unsigned stride=32;
#else
    constexpr unsigned stride=8192;
#endif
    if (p.calls>32 && p.calls%stride) return p.fast(r,mem);

    static std::uint8_t initial[16384],result[16384];
    Vu0Regs before,after;
    std::memcpy(&before,&r,sizeof r);
    std::memcpy(initial,mem,sizeof initial);
    written=read=0;
    diverged=false;
    comparing=true;
    std::int64_t predicted=-1,actual=-1;
    g_capture=&predicted;
    g_reference_dry=true;
    p.fast(r,mem);
    g_reference_dry=false;
    std::memcpy(&after,&r,sizeof r);
    std::memcpy(result,mem,sizeof result);
    std::memcpy(&r,&before,sizeof r);
    std::memcpy(mem,initial,sizeof initial);
    g_capture=&actual;
    p.original(r,mem);
    g_capture=nullptr;
    comparing=false;
    ++p.checked;
    p.sent+=read;
    const bool regs=std::memcmp(&after,&r,sizeof r)!=0;
    const bool data=std::memcmp(result,mem,sizeof result)!=0;
    if (predicted!=actual || regs || data || read!=written || diverged) {
        ++p.mismatches;
        std::fprintf(stderr,"[arm-vu] mismatch %016llX call %u regs %d memory %d packets %u/%u changed %d hop %lld/%lld\n",
            static_cast<unsigned long long>(p.key),p.calls,int(regs),int(data),read,written,int(diverged),
            static_cast<long long>(predicted),static_cast<long long>(actual));
    }
    if (actual>=0) interpret(1,static_cast<std::uint32_t>(actual));
}
void install() {
    const ProgramFn wrappers[]={dispatch<0>,dispatch<1>,dispatch<2>,dispatch<3>,dispatch<4>};
    static_assert(std::size(wrappers)==std::size(programs));
    for (unsigned i=0;i<std::size(programs);++i) {
        auto &p=programs[i];
        auto it=g_programs.find(p.key);
        if (it==g_programs.end() || it->second==wrappers[i]) continue;
        p.original=it->second;
        it->second=wrappers[i];
    }
}
void report() {
    if (auto *f=std::fopen(NX_LOGS "vu-arm.csv","w")) {
        std::fputs("key,calls,checked,kicks,mismatches\n",f);
        for (const auto &p:programs)
            std::fprintf(f,"%016llX,%u,%u,%u,%u\n",static_cast<unsigned long long>(p.key),
                p.calls,p.checked,p.sent,p.mismatches);
        std::fclose(f);
    }
}
} // namespace nxarm
