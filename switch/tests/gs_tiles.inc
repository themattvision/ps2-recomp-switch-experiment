// Execute the candidate GPU work lists on ARM with the real rasterizer.
// Only fixed, disjoint colour/depth surfaces and read-only textures can
// change traversal order. Any transfer or unmatched draw drains the queue.
struct TileTrial : scene::SceneBatch<TileTrial> {
    std::vector<unsigned> runs;
    unsigned refs=0, rejected=0, occupied=0;
    void drain() {
        if (draws.empty()) return;
        bins.seal();
        if (scene::output) scene::prepare(bins,materials,draws);
        runs.push_back(unsigned(draws.size()));
        refs+=bins.refs;
        for (unsigned i=0;i<Tiles::count;++i) {
            const int x=(i%Tiles::cols)*8, y=(i/Tiles::cols)*8;
            occupied+=bins.offsets[i]!=bins.offsets[i+1];
            for (auto k=bins.offsets[i];k<bins.offsets[i+1];++k) {
                const auto &d=draws[bins.ids[k]];
                const auto &m=materials[d.mat];
                auto setup=m.setup;
                setup.clut=m.palette.data();
                setup.scax0=x; setup.scax1=x+7;
                setup.scay0=y; setup.scay1=y+7;
                raster::triangle(setup,d.v);
            }
        }
        if (scene::output) scene::compare(bins,draws.size());
        bins.clear();
        draws.clear();
        materials.clear();
    }

    void report() {
        if (runs.empty()) throw std::runtime_error("Nessun gruppo da verificare");
        std::sort(runs.begin(),runs.end());
        std::fprintf(stderr,"tiles queued=%u empty=%u fallback=%u batches=%zu median=%u max=%u refs=%u occupied=%u\n",
                     queued,skipped,rejected,runs.size(),runs[runs.size()/2],runs.back(),refs,occupied);
    }
} tiles;
