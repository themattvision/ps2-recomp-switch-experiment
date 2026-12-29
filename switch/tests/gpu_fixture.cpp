// Generate an offscreen workload with the real GS tables and CPU reference.
// The probe never reads game data or saves.
#include "../../runtime/src/gs/gs.cpp"
#include "../../runtime/src/gs/gpu/setup.hpp"

int main() {
    using namespace ps2::gs;
    build_tables();
    std::vector<std::uint32_t> tables;
    swizzle_tables(tables);
    constexpr unsigned width = 640, height = 448, tiles = width * height / 64;
    constexpr unsigned shape = 40, tile = shape + 56, lists = tile + 2 * (tiles + 1);
    std::vector<std::uint32_t> data(lists + tiles);
    std::uint32_t params[64]{tile, shape, 0, tiles, lists, 0, 0, 1, 0, ~0u};
    State s{};
    s.prim = 3 | 16 | 256;
    s.prmodecont = s.colclamp = 1;
    auto &c = s.ctx[0];
    c.scissor = (639ull << 16) | (447ull << 48);
    c.frame = 10ull << 16;
    c.zbuf = 160;
    c.test = 0x50000;
    c.tex0 = 12288ull | (1ull << 14) | (6ull << 26) | (5ull << 30) | (1ull << 34);
    c.tex1 = 32 | 64;
    // The setup layout is shared with gpu.cpp and gs.wgsl. Use a single
    // constant texture, depth-tested triangles and two different tints.
    const std::uint32_t setup[40] = {
        2|16|512|2048|8192|16384, 0,10,0,0,5120,48,2u<<8,0,0,639u<<16,447u<<16,
        12288,1,0,6|(5<<8),0,0,0,0,0,0,0,~0u,~0u,
        3u<<20,1,0,0x56,~0u, 0,10,0,0x56,~0u, 160*8192,10,2048,0x56,~0u
    };
    std::copy_n(setup,40,data.data());
    for (unsigned i=0;i<tiles;i++) {
        data[tile+2*i] = i%80 | ((i/80)<<16);
        data[tile+2*i+1] = 2*i;
        data[lists+i] = 1u<<16;
    }
    data[tile+2*tiles+1] = 2*tiles;
    std::memset(memory()+(3u<<20),128,8192);
    for (unsigned i=0;i<2;++i) {
        Vertex v[3]{};
        v[0].x = i*width*16; v[0].y = i*height*16;
        v[1].x = width*16; v[2].y = height*16;
        for (auto &p:v) {
            p.r = i ? 110 : 20; p.g = 87; p.b = i ? 20 : 110; p.a = 128;
            p.z = 100+i; p.q = 1.f; p.u = p.x; p.v = p.y;
        }
        auto *rec = data.data()+shape+i*28;
        int box[4]{};
        if (!gpu::prim_setup::triangle(rec,box,v,0,0,1.f,setup[10],setup[11],true,false)) return 1;
        rec[2] = box[0] | (box[1]<<16);
        rec[3] = box[2] | (box[3]<<16);
        raster::draw(s,v,3);
    }
    std::uint32_t hash = 2166136261u;
    for (unsigned i=0;i<kMemorySize;++i) hash = (hash ^ memory()[i])*16777619u;
    std::uint32_t expected[3]{hash,2166136261u,2166136261u};
    for (unsigned y=0;y<height;y++) for (unsigned x=0;x<width;x++) {
        auto color=read_pixel(PSMCT32,0,10,x,y);
        auto depth=read_pixel(PSMZ32,5120,10,x,y);
        if (!color || !depth) return 2;
        expected[1]=(expected[1]^color)*16777619u;
        expected[2]=(expected[2]^depth)*16777619u;
    }
    auto write = [](const char *name, const void *buf, size_t size) {
        auto *file = std::fopen(name,"wb");
        if (!file || std::fwrite(buf,1,size,file)!=size || std::fclose(file)) std::exit(3);
    };
    write("tables.bin", tables.data(), tables.size()*4);
    write("params.bin", params, sizeof params);
    write("draw.bin", data.data(), data.size()*4);
    write("expected.bin", expected, sizeof expected);
    std::printf("CPU %08x, %u pixels\n", hash, width*height);
}
