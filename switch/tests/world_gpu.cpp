#include <array>
#include "../world_renderer.hpp"

using namespace nxsim::worldgpu;

// The red triangle is nearer than the blue one. The transparent green
// triangle must not punch a hole. Vary Q to exercise projection.
static int projection(FILE *log) {
    nxsim::World w{};
    w.pixels={0x80808080,0x800000ff,0x80ff0000};
    w.materials={{0,1,1,0},{0,1,1,64u<<8},{1,2,1,1}};
    for (auto [z,c,m]:std::array<std::array<unsigned,3>,3>{{
            {50000,0x80808080,2},{10000,0x80ff0000,0},{60000,0x0000ff00,1}}}) {
        w.vertices.push_back({31.5f,31.5f,float(z),0,0,c,m,1.f});
        w.vertices.push_back({159.5f,31.5f,float(z),1,0,c,m,.5f});
        w.vertices.push_back({31.5f,159.5f,float(z),0,0,c,m,2.f});
    }
    w.batches={{0,9,1}};
    std::vector<uint32_t> image;
    int rc=Renderer{}.run(log,w,&image);
    if (rc) return rc;
    const auto top=image[64*width+64], bottom=image[(height-65)*width+64];
    const auto near=image[48*width+100], far=image[36*width+140];
    std::fprintf(log,"projected top %08x bottom %08x samples %08x %08x\n",top,bottom,near,far);
    return top==0xff0000ff && bottom==background && near==top && far==0xffff0000 ? 0 : 14;
}

int main() {
    auto* log = std::fopen("sdmc:/switch/ProvaMondo/world-gpu.txt", "w");
    if (!log) return 1;
    auto* input = std::fopen("sdmc:/switch/ProvaMondo/world.bin", "rb");
    nxsim::World world;
    bool loaded = input && nxsim::load_world(input, world);
    if (input) std::fclose(input);
    std::fprintf(log, "%ux%u vertices %zu batches %zu materials %zu\n", width, height,
                 world.vertices.size(), world.batches.size(), world.materials.size());
    std::fflush(log);
    int result = loaded ? Renderer{}.run(log, world) : 1;
    if (!result) result=projection(log);
    std::fprintf(log, "esito %d\n", result);
    std::fclose(log);
    return result;
}
