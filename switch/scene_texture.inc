// Only non-wrapping levels, checked by SceneBatch::safe. Resolve the GS
// page once per span. A 32-bit block interleaves four pairs from two rows.
template<unsigned format>
void scene_texels(std::uint32_t *out, unsigned bp, unsigned bw, unsigned w, unsigned h,
                  const std::uint32_t *palette, unsigned csa) {
    static_assert(format==PSMCT32 || format==PSMT8 || format==PSMT4);
    constexpr unsigned pw=format==PSMCT32 ? 64 : 128;
    constexpr unsigned ph=format==PSMCT32 ? 32 : format==PSMT8 ? 64 : 128;
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;x+=pw) {
        const auto *page=g_memory+page_address(bp,bw,x,y,pw,ph);
        auto *dst=out+y*w+x;
        const unsigned n=std::min(w-x,pw);
        if constexpr (format==PSMCT32) {
            const auto *row=g_off32[y&31];
            unsigned i=0;
            for (;i+8<=n;i+=8) {
                const auto *src=page+row[i];
                for (unsigned j=0;j<4;++j) std::memcpy(dst+i+2*j,src+16*j,8);
            }
            for (;i<n;++i) std::memcpy(dst+i,page+row[i],4);
        } else if constexpr (format==PSMT8) {
            const auto *row=g_off8[y&63];
            for (unsigned i=0;i<n;++i) dst[i]=palette[page[row[i]]];
        } else {
            const auto *row=g_off4[y&127];
            const auto *bank=palette+(csa&15)*16;
            for (unsigned i=0;i<n;++i) {
                const unsigned k=row[i];
                dst[i]=bank[(page[k/2]>>((k&1)*4))&15];
            }
        }
    }
}
