// Optional, host-only analysis for gs_replay --groups file.gs [file.gs ...].
// The timers surround the CPU draw only. Never merge across a transfer, a
// sample boundary, a setup change or a change to the palette being read.
// Hazard estimates use conservative covers, not a GPU eligibility verdict.
// "prior" can include pages overwritten by an intervening upload. A "clear"
// run still needs ordered draw, depth, shading and precise blend semantics.
struct GroupProfile {
    using Pages = std::bitset<kMemorySize / 8192>;
    using Time = Clock::duration;
    struct Stats {
        std::vector<unsigned> lengths;
        unsigned draws=0, varying_q=0, shaded=0, linear0=0, longest=0, sample=0, first=0;
        unsigned peak_sample=0, peak_first=0, peak_count=0;
        Time elapsed{}, peak{};
    };
    std::map<std::string,Stats> families;
    unsigned sample=0, first=0, count=0, varying_q=0, shaded=0, linear0=0;
    Time elapsed{};
    Pages drawn;
    int x0=0, y0=0, x1=0, y1=0;
    Context ctx{};
    std::array<std::uint64_t,10> regs{};
    std::array<std::uint32_t,256> palette{};
    raster::Setup setup{};

    // Conservative address sets, including the second page when the base
    // isn't page aligned. A swizzled GS page is always 8192 bytes.
    static Pages pages(unsigned psm, unsigned bp, unsigned bw,
                       unsigned left, unsigned top, unsigned right, unsigned bottom) {
        unsigned w=64, h=32;
        switch (psm) {
        case PSMT4: w=128; h=128; break;
        case PSMT8: w=128; h=64; break;
        case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: h=64; break;
        }
        Pages out;
        for (unsigned y=top/h; y<=bottom/h; ++y)
            for (unsigned x=left/w; x<=right/w; ++x) {
                const auto a=page_address(bp,bw,x*w,y*h,w,h);
                out.set(wrap(a)/8192);
                out.set(wrap(a+8191)/8192);
            }
        return out;
    }

    static Pages texture(const raster::Setup &s) {
        Pages out;
        if (!s.tme) return out;
        const auto limit=[](int mode,unsigned bits,unsigned lo,unsigned hi) {
            if (mode==3) return lo | hi;
            if (mode==2) return std::max(lo,hi);
            return (1u<<bits)-1;
        };
        // Include all selectable levels, not just those estimated at vertices.
        const int last=s.mip && s.mmin>=2 ? s.mxl : 0;
        for (int i=0;i<=last;++i) {
            const auto l=raster::level_setup(s,i);
            out |= pages(l.tpsm,l.tbp,l.tbw,0,0,
                         limit(l.wms,l.tw,l.minu,l.maxu),limit(l.wmt,l.th,l.minv,l.maxv));
        }
        return out;
    }

    void draw(const State &st, unsigned n, unsigned index, Time cost) {
        const auto attr=(st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull);
        const auto &c=st.ctx[(attr>>9)&1];
        const decltype(regs) key{attr,st.scanmsk,st.texa,st.fogcol,st.colclamp,st.pabe,
                                 st.texclut,st.dimx,st.dthe,n};
        const auto psm=(c.tex0>>20)&63;
        const bool four=psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH;
        const unsigned entries=!(attr&16) ? 0 : four ? 16 : (psm==PSMT8 || psm==PSMT8H) ? 256 : 0;
        const auto *clut=st.clut+(four ? ((c.tex0>>56)&15)*16 : 0);
        if (count && (key!=regs || std::memcmp(&ctx,&c,sizeof c) ||
                      std::memcmp(palette.data(),clut,entries*sizeof(*clut)))) finish();
        if (!count) {
            first=index;
            regs=key;
            ctx=c;
            std::copy_n(clut,entries,palette.begin());
            setup=raster::make_setup(st);
            x0=y0=2048;
            x1=y1=-1;
        }
        ++count;
        elapsed+=cost;
        const auto &s=setup;
        const auto *v=st.queue;
        if (n==3 || (attr&7)==6) {
            // Same half-open screen bounds as triangle() and sprite().
            for (unsigned i=0;i<n;++i) {
                const int x=(int(v[i].x)-s.ofx+15)>>4, y=(int(v[i].y)-s.ofy+15)>>4;
                x0=std::min(x0,x); x1=std::max(x1,x-1);
                y0=std::min(y0,y); y1=std::max(y1,y-1);
            }
        } else {
            x0=s.scax0; x1=s.scax1; y0=s.scay0; y1=s.scay1;
        }
        if (n!=3) return;
        if (s.iip && (std::memcmp(&v[0].r,&v[1].r,4) || std::memcmp(&v[0].r,&v[2].r,4))) ++shaded;
        if (!s.tme) return;
        if (!s.fst && (v[0].q!=v[1].q || v[0].q!=v[2].q)) ++varying_q;
        // A screening estimate, never a reason to drop mipmaps from the
        // memory check. Interpolation and rounding happen inside the raster.
        for (unsigned i=0;i<3;++i) {
            const float q=s.fst ? 1.f : v[i].q;
            if (!std::isfinite(q) || !q || (!s.fst && std::signbit(q)!=std::signbit(v[0].q))) return;
            const auto p=s.mip ? raster::pick_level(s,q) : raster::Pick{0,0.f,s.bilinear};
            if (p.level || p.frac || !p.linear) return;
        }
        ++linear0;
    }

    void finish() {
        if (!count) return;
        const auto &s=setup;
        x0=std::max(x0,s.scax0); y0=std::max(y0,s.scay0);
        x1=std::min(x1,s.scax1); y1=std::min(y1,s.scay1);
        const auto target=[&](unsigned psm,unsigned bp) {
            if (x1<x0 || y1<y0) return Pages{};
            return pages(psm,bp,s.fbw,x0,y0,x1,y1);
        };
        const auto color=target(s.fpsm,s.fbp);
        const auto depth=s.zte && (!s.zmsk || s.ztst!=1) ? target(s.zpsm,s.zbp) : Pages{};
        const auto tex=texture(s);
        const auto writes=color | (s.zmsk ? Pages{} : depth);
        const char *risk=color.none() ? "empty_box" :
                         x1>=int(s.fbw*64) ? "pitch" :
                         (color&depth).any() ? "color_z" :
                         (tex&writes).any() ? "feedback" :
                         (tex&drawn).any() ? "prior" : "clear";
        drawn |= writes;
        // This is a reporting key only. Runs above always compare actual
        // base pointers, extents, LOD bias, region bounds and all registers.
        char name[256];
        std::snprintf(name,sizeof name,"%03x,%s,%02x,%02x,%02x,%u,%08x,%05x,%u,%u,%03x,%d,%d,%d,%u,%s",
                      unsigned(regs[0]&2047),!s.tme ? "none" : s.fst ? "UV" : "STQ",
                      s.tme ? s.tpsm : 64,s.fpsm,s.zpsm,unsigned(s.zmsk),s.fbmsk,
                      unsigned(ctx.test&0x7ffff),unsigned(s.abe),unsigned(s.fba),
                      s.tme ? unsigned(ctx.tex1&1023) : 0,s.tme ? s.wms : 0,s.tme ? s.wmt : 0,
                      s.tme ? s.tfx : 0,unsigned(s.tme && s.tcc),risk);
        auto &f=families[name];
        f.lengths.push_back(count);
        f.draws+=count;
        f.elapsed+=elapsed;
        f.varying_q+=varying_q;
        f.shaded+=shaded;
        f.linear0+=linear0;
        if (count>f.longest) {
            f.longest=count;
            f.sample=sample;
            f.first=first;
        }
        if (!f.peak_count || elapsed>f.peak) {
            f.peak=elapsed;
            f.peak_sample=sample;
            f.peak_first=first;
            f.peak_count=count;
        }
        count=varying_q=shaded=linear0=0;
        elapsed={};
    }

    void end_frame() {
        finish();
        drawn.reset();
        ++sample;
    }

    static void report(GroupProfile &plain,GroupProfile &cached) {
        if (plain.families.size()!=cached.families.size()) throw std::runtime_error("Famiglie diverse");
        std::vector<std::string> order;
        for (const auto &[name,f] : cached.families) {
            const auto &p=plain.families.at(name);
            if (p.lengths!=f.lengths || p.varying_q!=f.varying_q || p.shaded!=f.shaded || p.linear0!=f.linear0)
                throw std::runtime_error("Gruppi diversi con il riuso");
            order.push_back(name);
        }
        std::sort(order.begin(),order.end(),[&](const auto &a,const auto &b) {
            return cached.families.at(a).elapsed>cached.families.at(b).elapsed;
        });
        std::puts("attr,coords,tex_psm,frame_psm,z_psm,z_mask,fb_mask,test,blend,fba,filter,wrap_u,wrap_v,tfx,tcc,"
                  "page_risk_est,draws,groups,p50,p90,max,sample0,first_draw1,varying_q,shaded,linear0_est,"
                  "plain_ms,cached_ms,peak_sample0,peak_first_draw1,peak_count,peak_cached_ms");
        const auto ms=[](Time t) { return std::chrono::duration<double,std::milli>(t).count(); };
        for (const auto &name : order) {
            auto &f=cached.families.at(name);
            auto &v=f.lengths;
            std::sort(v.begin(),v.end());
            std::printf("%s,%u,%zu,%u,%u,%u,%u,%u,%u,%u,%u,%.6f,%.6f,%u,%u,%u,%.6f\n",name.c_str(),f.draws,
                        v.size(),v[(v.size()-1)/2],v[(9*v.size()-1)/10],f.longest,f.sample,f.first,
                        f.varying_q,f.shaded,f.linear0,ms(plain.families.at(name).elapsed),ms(f.elapsed),
                        f.peak_sample,f.peak_first,f.peak_count,ms(f.peak));
        }
        std::fprintf(stderr,"OK %u campioni, %u byte ciascuno, memoria identica senza e con riuso. "
                     "Tempi CPU dei disegni, rischio pagine e filtro ai vertici stimati.\n",cached.sample,kMemorySize);
    }
};
