// Opt-in replay experiment only. No path from the game to this code.
namespace stq {
#include "../stq_pack.inc"
using uint=std::uint32_t;
using std::clamp;
using std::floor;
using std::abs;
using std::fma;
uint floatBitsToUint(float value) {
    uint bits;
    std::memcpy(&bits,&value,sizeof bits);
    return bits;
}
constexpr uint width=640,height=448,tiles=width*height/64;
std::vector<uint> texels, bins, pixels;
std::vector<float> triangles;
#define STQ_PRECISE
#include "../stq_kernel.inc"
#undef STQ_PRECISE

struct Trial {
    std::array<std::vector<uint>,tiles> refs;
    unsigned first, count, seen=0;
    std::vector<uint> initial;
    bool started=false, complete=false;
    Trial(unsigned start,unsigned length):first(start),count(length) {}

    void snapshot() {
        triangles.clear();
        texels.resize(256*256);
        pixels.resize(width*height*2);
        for (uint y=0;y<256;++y)
            for (uint x=0;x<256;++x)
                texels[y*256+x]=read_pixel(PSMCT32,11840,4,x,y);
        for (uint y=0;y<height;++y) for (uint x=0;x<width;++x) {
            uint p=(y*width+x)*2;
            pixels[p]=read_pixel(PSMCT32,5120,10,x,y);
            pixels[p+1]=read_pixel(PSMZ16S,9600,10,x,y);
        }
        initial=pixels;
    }

    // Only export to the disposable emulator profile after both comparisons.
    void export_input(const char *path) const {
        std::FILE *f=std::fopen(path,"wbx");
        if (!f) throw std::runtime_error("Serve un file STQ nuovo");
        const auto append=[f](const auto &data) {
            uint size=data.size()*4;
            return std::fwrite(&size,4,1,f)==1 && std::fwrite(data.data(),1,size,f)==size;
        };
        bool ok=append(texels) && append(triangles) && append(bins) && append(initial) && append(pixels);
        if (std::fclose(f) || !ok) throw std::runtime_error("Scrittura STQ fallita");
    }

    void before(unsigned draw,unsigned kind) {
        if (draw<first || complete) return;
        if (!packing::matches(g_state,kind)) throw std::runtime_error("Stato incompatibile con la prova STQ");
        if (!started) { snapshot(); started=true; }
        ++seen;
        const uint p=triangles.size();
        float data[19];
        packing::Bounds box;
        if (!packing::pack(g_state.queue,data,box)) return;
        triangles.insert(triangles.end(),data,data+19);
        for (int y=box.t;y<=box.b;++y) for (int x=box.l;x<=box.r;++x) refs[y*80+x].push_back(p);
    }

    void boundary() const {
        if (started && !complete) throw std::runtime_error("Trasferimento nel gruppo STQ");
    }

    void after() {
        if (seen!=count || complete) return;
        complete=true;
        bins.resize(tiles+1);
        for (uint i=0;i<tiles;++i) {
            bins[i]=bins.size();
            bins.insert(bins.end(),refs[i].begin(),refs[i].end());
        }
        bins[tiles]=bins.size();
        unsigned colors=0,depths=0,changed=0;
        for (uint y=0;y<height;++y) for (uint x=0;x<width;++x) {
            uint p=(y*width+x)*2;
            uint z=pixels[p+1], col=pixels[p];
            shadePixel(x,y);
            changed+=pixels[p]!=col || pixels[p+1]!=z;
            colors+=pixels[p]!=read_pixel(PSMCT32,5120,10,x,y);
            depths+=pixels[p+1]!=read_pixel(PSMZ16S,9600,10,x,y);
        }
        std::printf("STQ %u disegni, %zu visibili o parziali, %zu riferimenti, %u pixel cambiati, "
                    "%u colori e %u profondità diversi\n",seen,triangles.size()/19,bins.size()-tiles-1,changed,colors,depths);
        if (!changed || colors || depths) throw std::runtime_error("Prova STQ fallita");
    }
};
}
