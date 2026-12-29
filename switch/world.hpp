#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace nxsim {
struct WorldVertex { float x,y,z,u,v; std::uint32_t color,material; float q=1; };
struct WorldMaterial { std::uint32_t offset,width,height,mode; };
struct WorldBatch { std::uint32_t first,count,flags; };
struct World {
    std::vector<WorldVertex> vertices;
    std::vector<WorldMaterial> materials;
    std::vector<std::uint32_t> pixels;
    std::vector<WorldBatch> batches;
    float center[3];
    float radius;
};
static_assert(sizeof(WorldVertex)==32 && sizeof(WorldMaterial)==16 && sizeof(WorldBatch)==12);

// Little-endian, shared by the mini and the Switch. Reject incomplete transfers
// and invalid shader indices before allocating device memory.
inline bool load_world(std::FILE *file, World &result) {
    std::uint32_t h[5];
    if (!file || std::fread(h,sizeof h,1,file)!=1 || h[0]!=0x32444c57 ||
        !h[1] || h[1]>1500000 || h[1]%3 || !h[2] || h[2]>4096 ||
        !h[3] || h[3]>(16u<<20) || !h[4] || h[4]>65536 || h[4]>h[1]/3) return false;
    World w{};
    if (std::fread(w.center,sizeof w.center,1,file)!=1 ||
        std::fread(&w.radius,sizeof w.radius,1,file)!=1 ||
        !std::isfinite(w.radius) || w.radius<=0) return false;
    for (float x:w.center) if (!std::isfinite(x)) return false;
    auto read=[&](auto &v,unsigned n) {
        v.resize(n);
        return std::fread(v.data(),sizeof(v[0]),n,file)==n;
    };
    // WLD2 stores the original world coordinates before projection. Only the
    // live GS stream needs Q. Expand backwards without a second vertex array.
    w.vertices.resize(h[1]);
    auto *bytes=reinterpret_cast<unsigned char*>(w.vertices.data());
    if (std::fread(bytes,28,h[1],file)!=h[1]) return false;
    for (unsigned i=h[1];i--;) {
        std::memmove(bytes+i*sizeof(WorldVertex),bytes+i*28,28);
        w.vertices[i].q=1;
    }
    if (!read(w.materials,h[2]) || !read(w.pixels,h[3]) ||
        !read(w.batches,h[4]) || std::fgetc(file)!=EOF || std::ferror(file)) return false;
    for (const auto &m:w.materials)
        if (!m.width || !m.height || m.width>4096 || m.height>4096 ||
            m.offset>=h[3] || m.width*m.height>h[3]-m.offset || (m.mode&0xfe000080u)) return false;
    for (const auto &v:w.vertices)
        if (v.material>=h[2] || !std::isfinite(v.x) || !std::isfinite(v.y) ||
            !std::isfinite(v.z) || !std::isfinite(v.u) || !std::isfinite(v.v)) return false;
    unsigned end=0;
    for (const auto &b:w.batches) {
        if (b.first!=end || !b.count || b.count%3 || b.count>h[1]-end) return false;
        const unsigned eq=(b.flags>>1)&511;
        if (eq!=0 && eq!=137 && eq!=177 && eq!=201 && eq!=209) return false;
        if ((b.flags>>10) > (eq==201 ? 128u : 0u)) return false;
        end+=b.count;
    }
    if (end!=h[1]) return false;
    result=std::move(w);
    return true;
}
}
