#include "../world.hpp"
#include <cstdio>

int main(int argc, char **argv) {
    if (argc!=2) return 2;
    auto *file=std::fopen(argv[1],"rb");
    if (!file) return 2;
    nxsim::World w;
    const bool ok=nxsim::load_world(file,w);
    std::fclose(file);
    if (!ok) return 1;
    std::printf("%zu %zu %zu %zu\n",w.vertices.size()/3,w.materials.size(),
                w.pixels.size(),w.batches.size());
}
