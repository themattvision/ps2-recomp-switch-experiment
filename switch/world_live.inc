// Included inside the GS renderer. All texture reads stay in the current
// VRAM snapshot. The caller expires the lookup on transfers and target changes.
struct WorldCapture {
    nxsim::World world{{},{},{},{},{320.f,224.f,32767.5f},32771.f};

    void invalidate() { textures.clear(); }
    void reset() {
        invalidate();
        materials.clear();
        world.vertices.clear();
        world.batches.clear();
        world.materials.clear();
        world.pixels.clear();
    }

    bool append(const State &st,int n) {
        const unsigned prim=st.prim&7;
        // The reference lot alone contains 111484 triangles. Use the same
        // upper bound as the standalone reader, allocating only on demand.
        if (n!=3 || prim<3 || prim>5 || world.vertices.size()+3>1500000) return false;
        const auto attr=(st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull);
        const auto &ctx=st.ctx[(attr>>9)&1];
        if (ctx.frame!=0xa00a0 || (ctx.zbuf&0xffffffffull)!=0x3a00012c ||
            ctx.scissor!=0x1bf0000027f0000ull || (attr&0x480)) return false;
        const auto s=raster::make_setup(st);
        if (!s.zte || s.ztst!=2 || s.date || s.fba || s.fge || s.scanmsk || s.pabe ||
            !s.colclamp || (s.ate && s.atst!=1 && (s.atst!=5 || s.afail))) return false;

        const unsigned eq=s.abe ? 1u+2u*(ctx.alpha&255) : 0u;
        if ((eq!=0 && eq!=137 && eq!=177 && eq!=201 && eq!=209) ||
            (eq==201 && s.fix>128)) return false;
        const unsigned flags=unsigned(!s.zmsk)|(eq<<1)|(eq==201 ? s.fix<<10 : 0u);
        const bool newBatch=world.batches.empty() || world.batches.back().flags!=flags;
        if (newBatch && world.batches.size()>=16384) return false;

        unsigned mode=s.ate && s.atst==5 ? s.aref<<8 : 0u;
        if (eq==209) mode|=(1u<<24)|(s.fix<<16);
        unsigned w=1,h=1;
        if (s.tme) {
            if (((ctx.tex0>>26)&15)>10 || ((ctx.tex0>>30)&15)>10 || !s.tbw ||
                (s.tpsm!=PSMCT32 && (s.cpsm!=PSMCT32 || (s.tpsm!=PSMT8 && s.tpsm!=PSMT4)))) return false;
            w=1u<<s.tw;
            h=1u<<s.th;
            if (s.wms>1 || s.wmt>1) return false;
            mode|=unsigned(s.tfx)|(unsigned(s.tcc)<<2)|(unsigned(s.wms)<<3)|(unsigned(s.wmt)<<5);
            const unsigned pw=s.tpsm==PSMCT32 ? 64 : 128;
            const unsigned ph=s.tpsm==PSMCT32 ? 32 : s.tpsm==PSMT8 ? 64 : 128;
            const auto end=page_address(s.tbp,s.tbw,w-1,h-1,pw,ph)+8192;
            // Both current render surfaces occupy [5120,11840) in GS blocks.
            if (end>kMemorySize || (s.tbp<11840 && end>5120u*256)) return false;
        }

        nxsim::WorldVertex out[3]{};
        for (unsigned i=0;i<3;++i) {
            const auto &v=st.queue[i];
            if (v.x>65535 || v.y>65535 || v.z>65535) return false;
            auto &o=out[i];
            o.x=(float(v.x)-s.ofx)/16.f;
            o.y=(float(v.y)-s.ofy)/16.f;
            o.z=float(v.z);
            o.q=1.f;
            if (s.tme && s.fst) {
                if (v.u>16383 || v.v>16383) return false;
                o.u=float(v.u)/(16*w);
                o.v=float(v.v)/(16*h);
            } else if (s.tme) {
                if (!(v.q>0.f) || !std::isfinite(v.q) || !std::isfinite(1.f/v.q)) return false;
                o.q=v.q;
                o.u=v.s/v.q;
                o.v=v.t/v.q;
                if (!std::isfinite(o.u) || !std::isfinite(o.v)) return false;
            }
            const auto &color=s.iip ? v : st.queue[2];
            o.color=unsigned(color.r)|(unsigned(color.g)<<8)|(unsigned(color.b)<<16)|(unsigned(color.a)<<24);
        }

        // WLD2 uses the base mip level. Keep palette contents in the key's
        // entry because the GS can reload its CLUT without a VRAM transfer.
        const unsigned bank=s.tpsm==PSMT4 ? s.csa&15u : 0u;
        const unsigned entries=s.tpsm==PSMT8 ? 256u : s.tpsm==PSMT4 ? 16u : 0u;
        const auto *palette=st.clut+bank*16;
        TextureKey key{s.tbp,s.tbw,s.tpsm,w,h,bank};
        unsigned offset=0;
        bool decode=false;
        if (s.tme) {
            const auto previous=textures.find(key);
            decode=previous==textures.end() ||
                (entries && std::memcmp(previous->second.palette.data(),palette,entries*sizeof(*palette)));
            offset=decode ? unsigned(std::max(std::size_t(1),world.pixels.size())) : previous->second.offset;
            if (decode && offset+w*h>(4u<<20)) return false;
        }
        const auto materialKey=std::make_pair(offset,mode);
        auto material=materials.find(materialKey);
        if (material==materials.end() && world.materials.size()>=4096) return false;

        if (world.pixels.empty()) world.pixels.push_back(0x80808080);
        if (decode) {
            world.pixels.resize(offset+w*h);
            auto *dst=world.pixels.data()+offset;
            if (s.tpsm==PSMCT32) scene_texels<PSMCT32>(dst,s.tbp,s.tbw,w,h,st.clut,bank);
            else if (s.tpsm==PSMT8) scene_texels<PSMT8>(dst,s.tbp,s.tbw,w,h,st.clut,bank);
            else scene_texels<PSMT4>(dst,s.tbp,s.tbw,w,h,st.clut,bank);
            auto &entry=textures[key];
            entry.offset=offset;
            entry.palette.assign(palette,palette+entries);
        }
        if (material==materials.end()) {
            material=materials.emplace(materialKey,unsigned(world.materials.size())).first;
            world.materials.push_back({offset,w,h,mode});
        }
        for (auto &v:out) v.material=material->second;
        if (newBatch) world.batches.push_back({unsigned(world.vertices.size()),0,flags});
        world.vertices.insert(world.vertices.end(),out,out+3);
        world.batches.back().count+=3;
        return true;
    }

private:
    using TextureKey=std::array<unsigned,6>;
    struct Texture { unsigned offset; std::vector<unsigned> palette; };
    std::map<TextureKey,Texture> textures;
    std::map<std::pair<unsigned,unsigned>,unsigned> materials;
};
