// Same-build ARM64 fixtures from ProvaMini only. Never read a game save.
#ifdef PS2_TEST_NX_PAGES
#include "gs_pages.inc"
#include "../scene_tiles.inc"
#endif
#include "../../runtime/src/gs/gs.cpp"
#include "../../runtime/src/gs/raster.cpp"
#include <array>
#include <bitset>
#include <fstream>
#include <map>
#include <string>

namespace {
using namespace ps2::gs;
using Clock = std::chrono::steady_clock;
struct Reader {
    const std::uint8_t *p, *end;
    const std::uint8_t *take(std::size_t n) {
        if (n > std::size_t(end-p)) throw std::runtime_error("Cattura troncata");
        auto *start=p;
        p+=n;
        return start;
    }
    template<class T> void read(T &v) { std::memcpy(&v,take(sizeof(v)),sizeof(v)); }
    template<class T> T get() { T v; read(v); return v; }
};

struct Cost { unsigned count=0; double ms=0; };
#include "gs_groups.inc"
#include "stq_trial.inc"
#ifdef PS2_TEST_NX_PAGES
#include "scene_trial.inc"
#include "gs_tiles.inc"
#endif

double run(Reader r, bool cached, bool profile, bool continuing=false, GroupProfile *groups=nullptr,
           stq::Trial *trial=nullptr) {
    if (r.get<unsigned>()!=0x47533032u || r.get<std::size_t>()!=sizeof(State) ||
        r.get<std::size_t>()!=sizeof(Transfer)) throw std::runtime_error("Formato GS incompatibile");
    if (continuing) {
        if (std::memcmp(g_memory,r.take(kMemorySize),kMemorySize))
            throw std::runtime_error("Campioni non consecutivi");
    } else r.read(g_memory);
    unsigned draws=0, uploads=0, copies=0;
    std::array<Cost,8*65> costs{};
    const auto start=Clock::now();
    while (const auto tag=r.get<unsigned>()) {
        const auto kind=tag&~8u;
        if (!(tag&8u) && !(draws+uploads+copies)) throw std::runtime_error("Manca la tavolozza iniziale");
        std::memcpy(&g_state,r.take(offsetof(State,clut)),offsetof(State,clut));
        if (tag&8u) r.read(g_state.clut);
#ifdef PS2_TEST_NX_PAGES
        page_probe::begin(g_state,kind);
        if (page_probe::s.mode==4) {
            if (page_probe::s.device) {
                if (tiles.submit(g_state)) { ++draws; continue; }
                ++tiles.rejected;
            }
            tiles.drain();
        }
#endif
        if (kind>=1 && kind<=3) {
            ++draws;
            if (trial) trial->before(draws,kind);
            const auto before=(profile || groups) ? Clock::now() : Clock::time_point{};
            if (cached) memo::draw(g_state,kind);
            else raster::draw(g_state,g_state.queue,kind);
            if (trial) trial->after();
            if (groups) groups->draw(g_state,kind,draws,Clock::now()-before);
            if (profile) {
                const auto elapsed=Clock::now()-before;
                const auto attr=(g_state.prmodecont&1) ? g_state.prim : g_state.prmode;
                const auto &ctx=g_state.ctx[(attr>>9)&1];
                const unsigned format=(attr&16) ? (ctx.tex0>>20)&63 : 64;
                auto &c=costs[(g_state.prim&7)*65+format];
                ++c.count;
                c.ms+=std::chrono::duration<double,std::milli>(elapsed).count();
            }
        } else if (kind==4) {
            if (trial) trial->boundary();
            if (groups) groups->finish();
            ++uploads;
            r.read(g_transfer); r.read(g_carried); r.read(g_carry);
            if (g_carried>2) throw std::runtime_error("Trasferimento non valido");
            const auto bytes=r.get<std::size_t>();
            feed_image(r.take(bytes),bytes);
        } else if (kind==5) {
            if (trial) trial->boundary();
            if (groups) groups->finish();
            ++copies;
            local_copy();
        } else throw std::runtime_error("Operazione GS non riconosciuta");
    }
#ifdef PS2_TEST_NX_PAGES
    tiles.drain();
    page_probe::flush(g_memory,page_probe::End);
#endif
    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    const auto *expected=r.take(kMemorySize);
    if (r.p!=r.end || !draws) throw std::runtime_error("Campione vuoto o dati residui");
    if (std::memcmp(expected,g_memory,kMemorySize)) {
        unsigned bad=0, first=kMemorySize;
        for (unsigned i=0;i<kMemorySize;++i)
            if (expected[i]!=g_memory[i]) { ++bad; first=std::min(first,i); }
        std::fprintf(stderr,"VRAM diversa, %u byte, primo %x, riuso %d\n",bad,first,int(cached));
        throw std::runtime_error("Confronto fallito, tempi scartati");
    }
    if (groups) groups->end_frame();
    if (trial && !trial->complete) throw std::runtime_error("Gruppo STQ incompleto");
    if (profile) {
        std::printf("%u disegni, %u invii, %u copie locali\n",draws,uploads,copies);
        for (unsigned i=0;i<costs.size();++i)
            if (costs[i].count)
                std::printf("prim %u texture %02x, %u disegni, %.3f ms\n",i/65,i%65,costs[i].count,costs[i].ms);
    }
    return ms;
}
}

static std::vector<std::uint8_t> load(const char *path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    auto n=input.tellg();
    if (n<=0 || n>(96<<20)) throw std::runtime_error("Dimensione della cattura non valida");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(n));
    if (!input.seekg(0).read(reinterpret_cast<char*>(data.data()),n))
        throw std::runtime_error("Lettura della cattura fallita");
    return data;
}

int main(int argc,char **argv) try {
    const bool groups=argc>1 && !std::strcmp(argv[1],"--groups");
    if (groups) { ++argv; --argc; }
#ifdef PS2_TEST_NX_PAGES
    static_assert(page_probe::size == kMemorySize);
    if (argc==4 && !std::strcmp(argv[1],"--scene")) {
        build_tables();
        page_probe::reset(4);
        scene::output=argv[3];
        auto data=load(argv[2]);
        run({data.data(),data.data()+data.size()},false,false);
        scene::save();
        return 0;
    }
    if (argc<3 || argc>10 || std::strcmp(argv[1],"--pages")) return 2;
    build_tables();
    page_probe::header();
    for (unsigned mode=1;mode<=4;++mode) {
        page_probe::reset(mode);
        for (int i=2;i<argc;++i) {
            const auto data=load(argv[i]);
            run({data.data(),data.data()+data.size()},false,false,i!=2);
        }
        if (mode==4) tiles.report();
        else page_probe::report();
    }
    return 0;
#endif
    if (argc<2 || argc>9) return 2;
    build_tables();
    if (!groups && (argc==5 || argc==6) && !std::strcmp(argv[1],"--stq")) {
        const auto number=[](const char *v) {
            std::size_t n=0;
            const auto x=std::stoul(v,&n);
            if (v[n] || !x || x>1000000) throw std::runtime_error("Intervallo STQ non valido");
            return unsigned(x);
        };
        stq::Trial trial(number(argv[2]),number(argv[3]));
        auto data=load(argv[4]);
        run({data.data(),data.data()+data.size()},false,false,false,nullptr,&trial);
        if (argc==6) trial.export_input(argv[5]);
        return 0;
    }
    if (argc>2 || groups) {
        // One cold start per process. Preserve both VRAM and the cache as
        // the character moves, never warming either on a repeated picture.
        std::vector<std::vector<std::uint8_t>> frames;
        for (int i=1;i<argc;++i) frames.push_back(load(argv[i]));
        double total[2]{};
        GroupProfile analysis[2];
        for (unsigned mode=0;mode<2;++mode) {
            for (std::size_t i=0;i<frames.size();++i) {
                const auto &data=frames[i];
                const double ms=run({data.data(),data.data()+data.size()},mode,false,i!=0,
                                    groups ? &analysis[mode] : nullptr);
                total[mode]+=ms;
                if (!groups) std::printf("campione %zu riuso %u %.3f ms\n",i,mode,ms);
            }
        }
        if (groups) {
            GroupProfile::report(analysis[0],analysis[1]);
            return 0;
        }
        std::printf("OK movimento %zu, senza riuso %.3f ms, con riuso %.3f ms\n",
                    frames.size(),total[0],total[1]);
        return 0;
    }
    const auto data=load(argv[1]);
    Reader r{data.data(),data.data()+data.size()};
    run(r,false,true);
    run(r,true,false);
    std::array<double,7> plain{},cached{};
    for (unsigned i=0;i<plain.size();++i) {
        plain[i]=run(r,false,false);
        cached[i]=run(r,true,false);
    }
    std::sort(plain.begin(),plain.end());
    std::sort(cached.begin(),cached.end());
    std::printf("OK 16 confronti su %u byte, mediane mini senza riuso %.3f ms, con riuso %.3f ms\n",
                kMemorySize,plain[3],cached[3]);
    return 0;
} catch (const std::exception &e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
