// Included by the host replay and Switch runtime after raster.cpp.
#include "scene_texture.inc"
template<class Owner> struct SceneBatch {
    using Tiles=nxsim::SceneTiles;
    struct Material {
        raster::Setup setup;
        std::array<std::uint32_t,512> palette;
    };
    struct Draw { Vertex v[3]; unsigned mat; };
    Tiles bins;
    std::vector<Material> materials;
    std::vector<Draw> draws;
    unsigned queued=0, skipped=0;
    Context ctx{};
    std::array<std::uint64_t,6> key{};

    // With these fixed surfaces [5120,11840) in units of 256 bytes,
    // a texture completely above both targets cannot observe earlier draws.
    // Use the GS page stride and require even the last page not to wrap.
    static bool safe(const raster::Setup &s) {
        if (!s.tme) return true;
        for (int n=0;n<=(s.mip ? s.mxl : 0);++n) {
            const auto l=n ? raster::level_setup(s,n) : s;
            unsigned w=64,h=32;
            if (l.tpsm==PSMT8 || l.tpsm==PSMT4) {
                w=128; h=l.tpsm==PSMT4 ? 128 : 64;
            } else if (l.tpsm!=PSMCT32) return false;
            const auto last=page_address(l.tbp,l.tbw,(1u<<l.tw)-1,(1u<<l.th)-1,w,h);
            if (l.tbp<11840 || last>kMemorySize-8192) return false;
        }
        return true;
    }

    bool submit(const State &st) {
        const auto attr=(st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull);
        const auto &c=st.ctx[(attr>>9)&1];
        if (c.scissor!=0x1bf0000027f0000ull || c.xyoffset!=0x720800006c08ull) return false;
        const auto &v=st.queue;
        for (const auto &p:v) if (p.x>65535 || p.y>65535) return false;
        const auto x=[](unsigned a){ return (int(a)-0x6c08+15)>>4; };
        const auto y=[](unsigned a){ return (int(a)-0x7208+15)>>4; };
        int l=std::max(0,x(std::min({v[0].x,v[1].x,v[2].x})));
        int r=std::min(639,x(std::max({v[0].x,v[1].x,v[2].x}))-1);
        int t=std::max(0,y(std::min({v[0].y,v[1].y,v[2].y})));
        int b=std::min(447,y(std::max({v[0].y,v[1].y,v[2].y}))-1);
        if (l>r || t>b) { ++skipped; return true; }
        Tiles::Box box{unsigned(l)/8,unsigned(t)/8,unsigned(r)/8,unsigned(b)/8};
        if (!bins.fits(box) || materials.size()>=512) static_cast<Owner*>(this)->drain();
        const decltype(key) current{attr,st.scanmsk,st.texa,st.fogcol,st.colclamp,st.pabe};
        const bool indexed=(attr&16) && ((c.tex0>>20)&63)!=0;
        if (materials.empty() || current!=key || std::memcmp(&ctx,&c,sizeof c) ||
            (indexed && std::memcmp(materials.back().palette.data(),st.clut,sizeof st.clut))) {
            const auto s=raster::make_setup(st);
            if (!safe(s)) return false;
            ctx=c; key=current;
            auto &m=materials.emplace_back();
            m.setup=s;
            m.setup.clut=nullptr;
            if (indexed) std::copy_n(st.clut,512,m.palette.begin());
        }
        if (!bins.append(box)) return false;
        draws.push_back({{v[0],v[1],v[2]},unsigned(materials.size()-1)});
        ++queued;
        return true;
    }

};
template<class Materials,class Draws>
bool encode(const nxsim::SceneTiles &tiles,const Materials &materials,const Draws &draws,
            std::vector<uint> &texels,std::vector<float> &triangles,std::vector<uint> &bins,unsigned &passMask) {
    using Tiles=nxsim::SceneTiles;
    texels.clear();
    passMask=0;
    std::vector<uint> bases;
    // The local VRAM snapshot cannot change during a batch. Share decoded
    // levels between materials differing only in bias or lighting.
    std::map<std::vector<uint>,uint> atlas;
    for (const auto &m:materials) {
        auto s=m.setup;
        if (!s.zte || s.ztst!=2 || s.ate || s.date || s.fge || s.scanmsk || s.fba ||
            !s.iip || !s.colclamp || s.pabe ||
            (s.abe && (s.a!=0 || s.b!=2 || s.c!=1 || s.d!=1)) ||
            (s.tme && (!s.tcc || s.fst || !s.bilinear || s.zmsk)) ||
            (s.tme && !s.abe && (s.tfx || s.mxl!=5 || s.mmin!=5 || s.lodl || s.lcm || !s.mip)) ||
            (s.tme && s.abe && (s.wms || s.wmt || s.tfx!=1 || s.mip || s.cpsm!=PSMCT32)))
            return false;
        if (!s.tme) { bases.push_back(0); continue; }
        s.clut=m.palette.data();
        std::vector<uint> key{s.tpsm,s.tw,s.th,s.tbp,s.tbw,s.csa};
        if (s.abe) key.insert(key.end(),m.palette.begin(),m.palette.end());
        else for (int i=1;i<=5;++i) {
            key.push_back(s.lbp[i]); key.push_back(s.lbw[i]);
        }
        auto [it,inserted]=atlas.emplace(std::move(key),texels.size());
        bases.push_back(it->second);
        if (!inserted) continue;
        for (int n=0;n<=(s.abe?0:5);++n) {
            const auto level=n ? raster::level_setup(s,n) : s;
            if (texels.size()+(1u<<(level.tw+level.th))>(1u<<21))
                return false;
            const auto base=texels.size();
            unsigned w=1u<<level.tw,h=1u<<level.th;
            texels.resize(base+w*h);
            auto decode=[&]<unsigned fmt>() {
                scene_texels<fmt>(texels.data()+base,level.tbp,level.tbw,w,h,level.clut,level.csa);
            };
            if (level.tpsm==PSMCT32) decode.template operator()<PSMCT32>();
            else if (level.cpsm==PSMCT32 && level.tpsm==PSMT8) decode.template operator()<PSMT8>();
            else if (level.cpsm==PSMCT32 && level.tpsm==PSMT4) decode.template operator()<PSMT4>();
            else return false;
        }
    }
    triangles.assign(draws.size()*36,0.f);
    unsigned index=0;
    for (const auto &d:draws) {
        const auto &s=materials[d.mat].setup;
        float *record=triangles.data()+36*index++;
        stq::packing::Bounds box;
        for (const auto &v:d.v)
            if (v.z>65535 || (s.tme && (!std::isfinite(v.s) || !std::isfinite(v.t) || !std::isfinite(v.q))))
                return false;
        if (!stq::packing::pack(d.v,record,box)) record[18]=0;
        const uint pass=!s.tme ? 2 : s.abe ? 1 : 0;
        passMask|=1u<<pass;
        record[19]=float(pass);
        for (unsigned j=0;j<3;++j) {
            const auto &v=d.v[j];
            record[20+4*j]=v.r; record[21+4*j]=v.g; record[22+4*j]=v.b; record[23+4*j]=v.a;
        }
        record[32]=float(bases[d.mat]);
        record[33]=float(s.tw); record[34]=float(s.th); record[35]=s.lodk;
    }
    bins.resize(Tiles::count+1);
    for (unsigned t=0;t<Tiles::count;++t) {
        bins[t]=bins.size();
        for (auto k=tiles.offsets[t];k<tiles.offsets[t+1];++k) {
            unsigned p=36*tiles.ids[k];
            if (triangles[p+18]!=0.f) bins.push_back(p);
        }
    }
    bins[Tiles::count]=bins.size();
    return true;
}
