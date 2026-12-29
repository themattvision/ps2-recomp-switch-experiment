// The only allowed state reads a 256x256 level-zero texture above both
// writable surfaces. The minimum Q keeps LOD negative for the matched TEX1.
namespace packing {
// Only PSMCT32 is accepted. Bits 37..63 describe the palette, which
// read_pixel does not consult for direct colour. Keep the texture address,
// pitch, format, dimensions, alpha and function exact.
constexpr bool direct_texture(std::uint64_t tex0) {
    constexpr std::uint64_t mask=(1ull<<37)-1;
    return (tex0&mask)==(0x7c68620012e40ull&mask);
}
static_assert(((0x7c68620012e40ull>>20)&63)==0);
struct Rejections {
    unsigned state=0, texture=0, filter=0, vertex=0;
    unsigned total() const { return state+texture+filter+vertex; }
};
inline bool matches(const State &s, unsigned kind, Rejections *miss=nullptr) {
    const auto &c=s.ctx[0];
    const auto attr=(s.prmodecont&1) ? s.prim : s.prmode;
    if (kind!=3 || (s.prim&7)!=4 || (attr&0x7f8)!=0x18 || c.test!=0x5040b)
        return false;
    if (s.scanmsk || c.frame!=0xa00a0 || c.zbuf!=0x3a00012c || c.fba!=1 ||
        c.xyoffset!=0x720800006c08ull || c.scissor!=0x1bf0000027f0000ull) {
        if (miss) ++miss->state;
        return false;
    }
    if (!direct_texture(c.tex0)) {
        if (miss) ++miss->texture;
        return false;
    }
    if (c.tex1!=0xffffffb500000174ull || c.clamp) {
        if (miss) ++miss->filter;
        return false;
    }
    for (const auto &v:s.queue) {
        if (v.x>65535 || v.y>65535 || v.z>65535 ||
            v.r!=128 || v.g!=128 || v.b!=128 || v.a!=128 ||
            !std::isfinite(v.s) || !std::isfinite(v.t) || !std::isfinite(v.q) ||
            v.q<0.1f || v.q>512.f || std::abs(v.s)>512.f || std::abs(v.t)>512.f) {
            if (miss) ++miss->vertex;
            return false;
        }
    }
    return true;
}
struct Bounds { int l,t,r,b; };
inline bool pack(const Vertex *vertices, float *v, Bounds &box) {
    for (int j=0;j<3;++j) {
        const auto &p=vertices[j];
        v[j*6]=(int(p.x)-0x6c08)/16.f;
        v[j*6+1]=(int(p.y)-0x7208)/16.f;
        v[j*6+2]=float(p.z);
        v[j*6+3]=p.s; v[j*6+4]=p.t; v[j*6+5]=p.q;
    }
    const float area=(v[6]-v[0])*(v[13]-v[1])-(v[12]-v[0])*(v[7]-v[1]);
    auto low=[v](int k) {return std::max(0,int(std::ceil(std::min({v[k],v[k+6],v[k+12]}))));};
    auto high=[v](int k,int n) {return std::min(n,int(std::ceil(std::max({v[k],v[k+6],v[k+12]}))))-1;};
    int l=low(0), t=low(1), r=high(0,640), b=high(1,448);
    if (!area || r<l || b<t) return false;
    v[18]=1.f/area;
    box={l/8,t/8,r/8,b/8};
    return true;
}
}
