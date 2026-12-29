// Compare the very same shader arithmetic on ARM before exporting the
// largest mixed batch to the offline Switch emulator.
namespace scene {
using uint=std::uint32_t;
using std::min; using std::max; using std::clamp; using std::floor;
using std::abs; using std::fma; using std::log2;
using stq::floatBitsToUint;
using stq::pixels; using stq::triangles; using stq::bins; using stq::texels;
#define STQ_PRECISE
#define SCENE_TILES
#include "../stq_kernel.inc"
#undef SCENE_TILES
#undef STQ_PRECISE
using Tiles=nxsim::SceneTiles;
const char *output=nullptr;
unsigned largest=0,compared=0,changed=0,total=0,passMask=0;
std::vector<uint> initial, payload;

#include "../scene_batch.inc"
template<class Materials,class Draws>
void prepare(const Tiles &tiles,const Materials &materials,const Draws &draws) {
    if (!encode(tiles,materials,draws,texels,triangles,bins,passMask))
        throw std::runtime_error("Stato grafico incompatibile con le tre passate");
    pixels.resize(640*448*2);
    for (uint y=0;y<448;++y) for (uint x=0;x<640;++x) {
        uint p=(y*640+x)*2;
        pixels[p]=read_pixel(PSMCT32,5120,10,x,y);
        pixels[p+1]=read_pixel(PSMZ16S,9600,10,x,y);
    }
    initial=pixels;
}

void compare(const Tiles &tiles,unsigned count) {
    unsigned colors=0,depths=0,writes=0;
    for (uint y=0;y<448;++y) for (uint x=0;x<640;++x) {
        const uint tile=(y/8)*80+x/8,p=(y*640+x)*2;
        if (tiles.offsets[tile]!=tiles.offsets[tile+1]) shadePixel(x,y);
        writes+=pixels[p]!=initial[p] || pixels[p+1]!=initial[p+1];
        const auto rgb=read_pixel(PSMCT32,5120,10,x,y);
        const auto z=read_pixel(PSMZ16S,9600,10,x,y);
        if ((pixels[p]!=rgb || pixels[p+1]!=z) && colors+depths<3)
            std::fprintf(stderr,"gruppo %u pixel %u,%u colore %08x/%08x profondita %u/%u\n",
                         compared,x,y,pixels[p],rgb,pixels[p+1],z);
        colors+=pixels[p]!=rgb;
        depths+=pixels[p+1]!=z;
    }
    if (colors || depths) throw std::runtime_error("Calcolo a tre passate diverso dal riferimento");
    ++compared; total+=count; changed+=writes;
    if (count<=largest || !writes || passMask!=7) return;
    largest=count;
    payload.clear();
    auto append=[](const auto &v) {
        auto n=v.size();
        payload.push_back(uint(n*4));
        auto pos=payload.size();
        payload.resize(pos+n);
        std::memcpy(payload.data()+pos,v.data(),n*4);
    };
    append(texels); append(triangles); append(bins); append(initial); append(pixels);
}
void save() {
    if (!largest || !changed) throw std::runtime_error("Nessun gruppo misto verificato");
    FILE *f=std::fopen(output,"wbx");
    if (!f) throw std::runtime_error("Destinazione di prova non disponibile");
    bool ok=std::fwrite(payload.data(),4,payload.size(),f)==payload.size();
    if (std::fclose(f) || !ok) throw std::runtime_error("Gruppo incompleto");
    std::printf("Scena ARM gruppi %u triangoli %u pixel modificati %u gruppo GPU %u\n",compared,total,changed,largest);
}
}
