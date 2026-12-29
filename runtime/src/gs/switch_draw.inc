// Included inside gs.cpp. The synchronous software rasterizer accesses VRAM
// only through get/put. Replay a draw only if every input still matches.
namespace memo {
constexpr unsigned block = 128, blocks = kMemorySize / block;
constexpr std::size_t budget = 32u << 20;
struct Access {
    std::uint64_t written;
    bool seen, read, dirty;
};
Access access[blocks]{};
alignas(64) std::uint8_t initial[kMemorySize];
// Texture, colour and depth can be megabytes apart. Visit only occupied
// blocks while retaining address order for coalesced comparisons and copies.
std::uint64_t touched[blocks / 64]{}, touched_groups[blocks / 4096]{};
static_assert(blocks % 4096 == 0);
bool recording = false;

template<unsigned size> inline void touch(unsigned address) {
    const unsigned i = address / block;
    auto &a = access[i];
    if (!a.seen) {
        std::memcpy(initial + i * block, g_memory + i * block, block);
        a.seen = true;
        auto &mask = touched[i / 64];
        if (!mask) touched_groups[i / 4096] |= 1ull << ((i / 64) % 64);
        mask |= 1ull << (i % 64);
    }
    if constexpr (!size) a.read = true;
    else {
        a.dirty = true;
        // All 16/32-bit GS accesses are naturally aligned. For smaller
        // writes keep the entire initial block as a dependency.
        if constexpr (size == 2 || size == 4)
            a.written |= (size == 4 ? 3ull : 1ull) << ((address & (block - 1)) >> 1);
        else a.read = true;
    }
}

struct Key {
    Context ctx;
    std::uint64_t prim, scanmsk, texa, fogcol, colclamp, pabe;
    Vertex vertices[3];
};
struct Run { unsigned offset, length, data; };
struct Entry {
    Key key;
    std::uint32_t palette[256];
    std::uint64_t used = 0;
    std::vector<Run> inputs, outputs;
    std::vector<std::uint8_t> bytes;

    bool replay() const {
        for (auto r : inputs)
            if (std::memcmp(g_memory + r.offset, bytes.data() + r.data, r.length)) return false;
        for (auto r : outputs)
            std::memcpy(g_memory + r.offset, bytes.data() + r.data, r.length);
        return true;
    }
    void capture() {
        inputs.clear(); outputs.clear(); bytes.clear();
        unsigned total = 0;
        const auto append = [&](std::vector<Run> &runs, unsigned offset) {
            if (!runs.empty() && runs.back().offset + runs.back().length == offset)
                runs.back().length += block;
            else runs.push_back({offset, block, 0});
            total += block;
        };
        for (unsigned g = 0; g < std::size(touched_groups); ++g) {
            for (auto mask = touched_groups[g]; mask; mask &= mask - 1) {
                const unsigned k = g * 64 + __builtin_ctzll(mask);
                for (auto bits = touched[k]; bits; bits &= bits - 1) {
                    const unsigned i = k * 64 + __builtin_ctzll(bits);
                    const auto &a = access[i];
                    // Copying a partial block also restores its unwritten
                    // neighbours, so keep the full input dependency.
                    if (a.read || a.written != ~0ull) append(inputs, i * block);
                    if (a.dirty) append(outputs, i * block);
                    access[i] = {};
                }
                touched[k] = 0;
            }
            touched_groups[g] = 0;
        }
        bytes.resize(total);
        unsigned pos = 0;
        const auto copy = [&](std::vector<Run> &runs, const std::uint8_t *base) {
            for (auto &r : runs) {
                r.data = pos;
                std::memcpy(bytes.data() + pos, base + r.offset, r.length);
                pos += r.length;
            }
        };
        copy(inputs, initial);
        copy(outputs, g_memory);
    }
    std::size_t capacity() const {
        return bytes.capacity() + (inputs.capacity() + outputs.capacity()) * sizeof(Run);
    }
};
Entry slots[384]{};
std::size_t allocated = 0;
std::uint64_t clock_id = 0, hits = 0;

// Moving geometry should not evict the UI. Use four candidates per bucket
// and only record a perspective triangle after seeing it twice.
Entry geometry[512][4]{};
std::size_t geom_bytes = 0;
std::uint64_t geom_hits = 0, geom_draws = 0;
void cached(const State &s, int n, const Key &key, bool perspective) {
    const auto &v = key.vertices;
    // Match fetch_wrapped. Four-bit textures address a single CSA bank,
    // eight-bit textures only the first 256 entries. Direct colour needs none.
    const unsigned psm = (key.ctx.tex0 >> 20) & 63;
    const bool indexed4 = psm == PSMT4 || psm == PSMT4HL || psm == PSMT4HH;
    const unsigned count = !(key.prim & 16) ? 0 : indexed4 ? 16 :
                           (psm == PSMT8 || psm == PSMT8H) ? 256 : 0;
    const auto *palette = s.clut + (indexed4 ? ((key.ctx.tex0 >> 56) & 15) * 16 : 0);
    const auto palette_bytes = count * sizeof(*palette);
    const unsigned hash = v[0].x * 0x9e3779b1u ^ v[1].y * 0x85ebca6bu ^
                          v[2].x * 0xc2b2ae35u ^ v[0].z * 0x27d4eb2du ^
                          unsigned(key.ctx.frame) * 0x165667b1u ^ unsigned(key.ctx.scissor >> 32) * 0x94d049bbu;
    Entry *begin = perspective ? geometry[hash >> 23] : slots;
    Entry *end = begin + (perspective ? 4 : std::size(slots));
    Entry *slot = begin;
    bool found = false;
    if (perspective) ++geom_draws;
    for (auto *p = begin; p != end; ++p) {
        auto &e = *p;
        if (e.used && e.key.vertices[0].x == key.vertices[0].x && e.key.vertices[0].y == key.vertices[0].y &&
            e.key.ctx.scissor == key.ctx.scissor && !std::memcmp(&e.key, &key, sizeof key) &&
            (!count || !std::memcmp(e.palette, palette, palette_bytes))) {
            if ((!perspective || !e.bytes.empty()) && e.replay()) {
                e.used = ++clock_id;
                ++hits;
                if (perspective) ++geom_hits;
                return;
            }
            slot = &e;
            found = true;
            break;
        }
        if (e.used < slot->used) slot = &e;
    }
    if (perspective && !found) {
        geom_bytes -= slot->capacity();
        if (slot->capacity()) *slot = {};
        slot->key = key;
        if (count) std::memcpy(slot->palette, palette, palette_bytes);
        slot->used = ++clock_id;
        return raster::draw(s, s.queue, n);
    }
    recording = true;
    raster::draw(s, s.queue, n);
    recording = false;
    auto &size = perspective ? geom_bytes : allocated;
    size -= slot->capacity();
    slot->key = key;
    if (count) std::memcpy(slot->palette, palette, palette_bytes);
    slot->used = ++clock_id;
    slot->capture();
    size += slot->capacity();
    if (perspective) {
        if (size > 2 * budget) {
            size -= slot->capacity();
            *slot = {};
        }
        return;
    }
    while (allocated > budget) {
        Entry *oldest = nullptr;
        for (auto &e : slots)
            if (e.used && (!oldest || e.used < oldest->used)) oldest = &e;
        if (!oldest) break;
        allocated -= oldest->capacity();
        *oldest = {};
    }
}

void software_draw(State &s, int n) {
    const auto prim = s.prim & 7;
    const auto attr = (s.prmodecont & 1) ? s.prim : prim | (s.prmode & ~7ull);
    auto &c = s.ctx[(attr >> 9) & 1];
    const auto plain = [&] { raster::draw(s, s.queue, n); };
    if (raster::g_probe.on || prim < 3 || prim > 6 || (prim != 6 && !(attr & 16))) return plain();
    int x0 = 65536, x1 = 0, y0 = 65536, y1 = 0;
    bool perspective = false;
    for (int i = 0; i < n; ++i) {
        const auto &v = s.queue[i];
        if (prim != 6 && (v.z != s.queue[0].z || v.q != s.queue[0].q)) perspective = true;
        x0 = std::min(x0, int(v.x)); x1 = std::max(x1, int(v.x));
        y0 = std::min(y0, int(v.y)); y1 = std::max(y1, int(v.y));
    }
    const auto saved = c.scissor;
    const int top = std::max(int(saved >> 32 & 2047), (y0 - int(c.xyoffset >> 32 & 65535) + 15) >> 4);
    const int bottom = std::min(int(saved >> 48 & 2047), ((y1 - int(c.xyoffset >> 32 & 65535) + 15) >> 4) - 1);
    if ((x1 - x0) * (bottom - top + 1LL) < (perspective ? 2048 : 384) * 16) return plain();
    Key key{};
    // Packed GIF writes may leave unrelated bits above these GS fields.
    // Only canonicalize the key, never the state passed to the rasterizer.
    key.prim = attr & 0x7ff;
    key.scanmsk = s.scanmsk; key.texa = s.texa; key.fogcol = s.fogcol;
    key.colclamp = s.colclamp & 1; key.pabe = s.pabe & 1;
    for (int i = 0; i < n; ++i) key.vertices[i] = s.queue[i];
    key.ctx = c;
    key.ctx.test &= 0x7ffff;
    // wrap_coord uses the region bounds only in modes 2 and 3. Each
    // direction is independent, even when the other one uses a region.
    if (!(c.clamp & 2)) key.ctx.clamp &= ~0xfffff0ull;
    if (!(c.clamp & 8)) key.ctx.clamp &= 0xffffff;
    // Equal nearest/nearest or linear/linear filters never select another
    // level, even with MXL > 0. Keep all LOD inputs for every mip filter
    // and for unequal filters, where the sign of the LOD matters.
    const unsigned mmag = (c.tex1 >> 5) & 1, mmin = (c.tex1 >> 6) & 7;
    if (mmin == mmag) key.ctx.tex1 &= 0xffffffffu;
    // Both loops visit rows in increasing order. Clipping strips changes
    // neither the original vertex coordinates nor the interpolation.
    const int step = x1 - x0 >= 480 * 16 ? 64 : 2048;
    for (int y = top; y <= bottom; y += step) {
        c.scissor = (saved & 0xffffffffu) | (std::uint64_t(y) << 32)
                    | (std::uint64_t(std::min(bottom, y + step - 1)) << 48);
        key.ctx.scissor = c.scissor;
        cached(s, n, key, perspective);
    }
    c.scissor = saved;
}
#if defined(NX_PAL_GPU) || defined(PS2_TEST_NX_PAL)
#include "../../../switch/pal_gpu.inc"
#endif
#ifdef NX_STQ_GPU
#include "../../../switch/stq_gpu.inc"
#endif
#ifdef NX_SCENE_GPU
namespace scene {
bool submit(const State &,int);
void flush();
#ifdef NX_WORLD_COMPARE
void invalidate_world();
#endif
}
#endif
// The two full-page passes in the PAL room preserve RGB, replace every
// alpha byte with 128 and reset the entire depth image. A whole page is
// just a permutation of pixels. There are no gaps or shared colour/Z pages
// here, so traverse the underlying bytes once instead of resolving every
// address, populating the draw cache and later comparing its input.
bool full_pages(const State &s) {
    const auto &c=s.ctx[0];
    if (raster::g_probe.on || recording || !(s.prmodecont & 1) || (s.prim & 2047)!=0x4e ||
        c.frame!=0xa00a0 || c.zbuf!=0x3a00012c || c.test!=0x3140a || c.alpha!=0x6a ||
        c.scissor!=0x1bf0000027f0000ull || c.xyoffset!=0x720800006c08ull || s.scanmsk) return false;
    const auto &p=s.queue[0], &q=s.queue[1];
    if (p.x!=27648 || p.y!=29184 || q.x!=37888 || q.y!=36352 || q.a!=128 ||
        (q.z!=0 && q.z!=65535)) return false;
    constexpr unsigned start=160*8192, depth=300*8192, pixels=640*448;
    static_assert(start+pixels*4==depth && depth+pixels*2<=kMemorySize);
#ifdef NX_DRAW_PROFILE
    const auto t0=switch_raster.measuring()?armGetSystemTick():0;
#endif
    for (unsigned i=start+3; i<depth; i+=4) g_memory[i]=128;
    std::memset(g_memory+depth,q.z ? 255 : 0,pixels*2);
#ifdef NX_DRAW_PROFILE
    if (t0) switch_raster.ticks+=armGetSystemTick()-t0;
#endif
    return true;
}
void draw(State &s, int n) {
#ifdef NX_SCENE_GPU
    if (scene::submit(s,n)) return;
#endif
#ifdef NX_STQ_GPU
    if (stq::submit(s,n)) return;
#endif
    if (n==2 && (s.prim & 7)==6 && full_pages(s)) return;
#if defined(NX_PAL_GPU) || defined(PS2_TEST_NX_PAL)
    if (n == 2 && pal::matches(s) && pal::run(s)) return;
#endif
    software_draw(s, n);
}
#ifdef NX_DRAW_PROFILE
void profile(State &s, int n) {
    const auto before = hits, inner = switch_raster.ticks, start = armGetSystemTick();
    draw(s, n);
    const auto elapsed = armGetSystemTick() - start;
    draw_ticks += elapsed;
    const unsigned attr = ((s.prmodecont & 1) ? s.prim : (s.prim & 7) | (s.prmode & ~7ull)) & 2047;
    const auto &c = s.ctx[(attr >> 9) & 1];
    const unsigned f = c.frame >> 24 & 63, t = attr & 16 ? c.tex0 >> 20 & 63 : 0;
    const unsigned z = c.zbuf >> 32 & 1, filter = attr & 16 ? c.tex1 & 1023 : 0, test = c.test & 0x7ffff;
    unsigned i = 0;
    for (; i < group_count; ++i) {
        const auto &g = groups[i];
        if (attr == g.attr && f == g.fpsm && t == g.tpsm && z == g.zmsk &&
            filter == g.filter && test == g.test) break;
    }
    if (i == std::size(groups)) return;
    if (i == group_count) groups[group_count++] = {attr, f, t, z, filter, test, 0, 0, 0, 0};
    auto &g = groups[i];
    ++g.count;
    g.reused += hits != before;
    g.ticks += elapsed;
    g.raster += switch_raster.ticks - inner;
}
#endif
} // namespace memo
