#include "raster.hpp"
#if defined(__aarch64__) && (defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER))
#include <arm_neon.h>
#define NX_RASTER_NEON 1
#endif
#ifdef __SWITCH__
#include "ps2/raster_timing.hpp"
#include <switch/arm/counter.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ps2::gs::raster {

#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
void pal_row(unsigned src, unsigned sw, unsigned dst, unsigned dw, unsigned y,
             unsigned first, unsigned last, unsigned top, unsigned bottom, unsigned fraction);
#endif

namespace {

struct Setup {
    bool iip, tme, fge, abe, fst;
    std::uint32_t fbp, fbw, fpsm, fbmsk;
    std::uint32_t zbp, zpsm;
    bool zmsk;
    bool ate, date, datm, zte;
    int atst, afail, ztst;
    std::uint32_t aref;
    int a, b, c, d;
    std::uint32_t fix;
    bool pabe, colclamp, fba;
    int scax0, scax1, scay0, scay1;
    int ofx, ofy;
    std::uint32_t tbp, tbw, tpsm, tw, th, cpsm, csa;
    bool tcc, bilinear;
    int tfx, wms, wmt;
    // Mipmapping (TEX1, MIPTBP1/2; docs/mipmap.md). `mip` is false when the level and the filter cannot depend on the pixel (one level
    // and the same filter for magnification and reduction): then the texture is sampled as before, level 0 with `bilinear`.
    bool mip;
    int lcm, mxl, mmag, mmin, lodl;
    float lodk;
    std::uint32_t lbp[7], lbw[7];
    std::uint32_t minu, maxu, minv, maxv;
    std::uint32_t ta0, ta1;
    bool aem;
    std::uint32_t fogcol;
    int scanmsk;
    const std::uint32_t *clut;
};

struct Attr {
    float r, g, b, a, s, t, q, f;
    double z;
};

int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

std::uint32_t expand16(std::uint32_t c, const Setup &s) {
    const std::uint32_t r = (c & 0x1Fu) << 3, g = ((c >> 5) & 0x1Fu) << 3, b = ((c >> 10) & 0x1Fu) << 3;
    std::uint32_t a;
    if (c & 0x8000u) a = s.ta1;
    else a = (s.aem && !(c & 0x7FFFu)) ? 0u : s.ta0;
    return r | (g << 8) | (b << 16) | (a << 24);
}

int wrap_coord(int v, int size, int mode, std::uint32_t min, std::uint32_t max) {
    switch (mode) {
    case 0: return v & (size - 1);
    case 1: return std::clamp(v, 0, size - 1);
    case 2: return std::clamp(v, static_cast<int>(min), static_cast<int>(max));
    default: return static_cast<int>((static_cast<std::uint32_t>(v) & min) | max);
    }
}

std::uint32_t fetch_wrapped(const Setup &s, int x, int y) {
    const std::uint32_t raw = read_pixel(s.tpsm, s.tbp, s.tbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    switch (s.tpsm) {
    case PSMCT32: case PSMZ32: return raw;
    case PSMCT24: case PSMZ24: return (raw & 0xFFFFFFu) | (((s.aem && !(raw & 0xFFFFFFu)) ? 0u : s.ta0) << 24);
    case PSMCT16: case PSMCT16S: case PSMZ16: case PSMZ16S: return expand16(raw, s);
    case PSMT8: case PSMT8H: {
        const std::uint32_t e = s.clut[raw & 255u];
        return s.cpsm == PSMCT32 || s.cpsm == PSMCT24 ? e : expand16(e, s);
    }
    case PSMT4: case PSMT4HL: case PSMT4HH: {
        const std::uint32_t e = s.clut[((s.csa & 15u) * 16u + (raw & 15u)) & 511u];
        return s.cpsm == PSMCT32 || s.cpsm == PSMCT24 ? e : expand16(e, s);
    }
    default: return raw;
    }
}

std::uint32_t fetch(const Setup &s, int x, int y) {
    return fetch_wrapped(s, wrap_coord(x, 1 << s.tw, s.wms, s.minu, s.maxu),
                         wrap_coord(y, 1 << s.th, s.wmt, s.minv, s.maxv));
}

std::uint32_t sample_with(const Setup &s, float u, float v, bool bilinear);

#ifdef NX_RASTER_NEON
// Expand one packed texel to an RGBA vector without a temporary array.
float32x4_t rgba_lanes(std::uint32_t texel) {
    const uint8x8_t bytes = vreinterpret_u8_u32(vdup_n_u32(texel));
    return vcvtq_f32_u32(vmovl_u16(vget_low_u16(vmovl_u8(bytes))));
}

std::uint32_t pack_lanes(float32x4_t rgba) {
    const uint16x4_t words = vmovn_u32(vcvtq_u32_f32(rgba + vdupq_n_f32(0.5f)));
    return vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(words, words))), 0);
}
inline std::uint32_t filter_rgba(std::uint32_t c00, std::uint32_t c10, std::uint32_t c01,
                                 std::uint32_t c11, float fx, float fy) {
    const auto a = rgba_lanes(c00), b = rgba_lanes(c10);
    const auto c = rgba_lanes(c01), d = rgba_lanes(c11);
    const auto top = a + (b - a) * fx;
    const auto bottom = c + (d - c) * fx;
    return pack_lanes(top + (bottom - top) * fy);
}
#endif

std::uint32_t sample(const Setup &s, float u, float v) {
    return sample_with(s, u, v, s.bilinear);
}

// The texture as mip level `n` sees it: its base pointer and buffer width (from MIPTBP1/2 or worked out, make_setup), its size (TW and TH
// shifted by the level, at least one texel) and the region of the clamp modes 2 and 3 shifted the same way.
Setup level_setup(const Setup &s, int n) {
    Setup l = s;
    l.tbp = s.lbp[n];
    l.tbw = s.lbw[n];
    l.tw = s.tw > static_cast<std::uint32_t>(n) ? s.tw - static_cast<std::uint32_t>(n) : 0u;
    l.th = s.th > static_cast<std::uint32_t>(n) ? s.th - static_cast<std::uint32_t>(n) : 0u;
    l.minu = s.minu >> n;
    l.maxu = s.maxu >> n;
    l.minv = s.minv >> n;
    l.maxv = s.maxv >> n;
    return l;
}

// The level of detail and what it picks (GS User's Manual, TEX1): LOD = K with LCM = 1, else (log2(1/|Q|) << L) + K, K a signed 7.4 number.
// LOD <= 0 magnifies (filter MMAG, level 0); LOD > 0 reduces (filter MMIN): see docs/mipmap.md for why 0 counts as magnifying. The *_MIPMAP_NEAREST modes take the level nearest to LOD,
// the *_MIPMAP_LINEAR modes blend the two levels around it by its fraction, never past MXL. NEAREST_* and LINEAR_* name the filter inside a level.
struct Pick {
    int level;
    float frac;  // weight of level + 1 (0: one level)
    bool linear;
};

Pick pick_level(const Setup &s, float q) {
    const float lod = s.lcm ? s.lodk : std::log2(1.0f / std::fabs(q)) * static_cast<float>(1 << s.lodl) + s.lodk;
    if (!(lod > 0.0f)) return {0, 0.0f, s.mmag != 0};
    if (s.mmin < 2) return {0, 0.0f, (s.mmin & 1) != 0};
    const bool linear = s.mmin >= 4;
    if (s.mxl == 0) return {0, 0.0f, linear};
    if (!(s.mmin & 1)) return {static_cast<int>(std::min(std::floor(lod + 0.5f), static_cast<float>(s.mxl))), 0.0f, linear};
    const float whole = std::floor(lod);
    if (whole >= static_cast<float>(s.mxl)) return {s.mxl, 0.0f, linear};
    return {static_cast<int>(whole), lod - whole, linear};
}

std::uint32_t blend_levels(std::uint32_t a, std::uint32_t b, float f) {
#ifdef NX_RASTER_NEON
    // Both samples are rounded RGBA bytes and the LOD fraction is in [0,1).
    // Keep the same interpolation order and round only after the blend.
    const auto x = rgba_lanes(a);
    return pack_lanes(x + (rgba_lanes(b) - x) * f);
#else
    std::uint32_t out = 0;
    for (int ch = 0; ch < 32; ch += 8) {
        const float x = static_cast<float>((a >> ch) & 0xFFu), y = static_cast<float>((b >> ch) & 0xFFu);
        out |= static_cast<std::uint32_t>(std::clamp(x + (y - x) * f + 0.5f, 0.0f, 255.0f)) << ch;
    }
    return out;
#endif
}

// u, v: texel coordinates of level 0; nu, nv: the normalized coordinates S/Q and T/Q (STQ) that the levels scale by their own size.
std::uint32_t sample_picked(const Setup &s, float u, float v, float nu, float nv, Pick p) {
    const auto at = [&](int n) {
        if (n == 0) return sample_with(s, u, v, p.linear);
        const Setup l = level_setup(s, n);
        if (s.fst) return sample_with(l, u / static_cast<float>(1 << n), v / static_cast<float>(1 << n), p.linear);
        return sample_with(l, nu * static_cast<float>(1 << l.tw), nv * static_cast<float>(1 << l.th), p.linear);
    };
    const std::uint32_t c = at(p.level);
    return p.frac > 0.0f ? blend_levels(c, at(p.level + 1), p.frac) : c;
}

std::uint32_t sample_mip(const Setup &s, float u, float v, float nu, float nv, float q) {
    return sample_picked(s, u, v, nu, nv, pick_level(s, q));
}

std::uint32_t sample_with(const Setup &s, float u, float v, bool bilinear) {
    if (!bilinear) return fetch(s, static_cast<int>(std::floor(u)), static_cast<int>(std::floor(v)));
    u -= 0.5f;
    v -= 0.5f;
    const int x0 = static_cast<int>(std::floor(u)), y0 = static_cast<int>(std::floor(v));
    const float fx = u - static_cast<float>(x0), fy = v - static_cast<float>(y0);
#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    const int left = wrap_coord(x0, 1 << s.tw, s.wms, s.minu, s.maxu);
    const int top_y = wrap_coord(y0, 1 << s.th, s.wmt, s.minv, s.maxv);
    const std::uint32_t c00 = fetch_wrapped(s, left, top_y);
    if (fx == 0.f && fy == 0.f) return c00;
    const int right = fx == 0.f ? left : wrap_coord(x0 + 1, 1 << s.tw, s.wms, s.minu, s.maxu);
    const int bottom_y = fy == 0.f ? top_y : wrap_coord(y0 + 1, 1 << s.th, s.wmt, s.minv, s.maxv);
    const std::uint32_t c10 = left == right ? c00 : fetch_wrapped(s, right, top_y);
    const std::uint32_t c01 = top_y == bottom_y ? c00 : fetch_wrapped(s, left, bottom_y);
    const std::uint32_t c11 = top_y == bottom_y ? c10 : left == right ? c01 : fetch_wrapped(s, right, bottom_y);
#else
    const std::uint32_t c00 = fetch(s, x0, y0);
    const std::uint32_t c10 = fetch(s, x0 + 1, y0), c01 = fetch(s, x0, y0 + 1), c11 = fetch(s, x0 + 1, y0 + 1);
#endif
#ifdef NX_RASTER_NEON
    return filter_rgba(c00, c10, c01, c11, fx, fy);
#else
    std::uint32_t out = 0;
    for (int ch = 0; ch < 32; ch += 8) {
        const float a = static_cast<float>((c00 >> ch) & 0xFFu), b = static_cast<float>((c10 >> ch) & 0xFFu);
        const float c = static_cast<float>((c01 >> ch) & 0xFFu), d = static_cast<float>((c11 >> ch) & 0xFFu);
        const float top = a + (b - a) * fx, bottom = c + (d - c) * fx;
        out |= static_cast<std::uint32_t>(std::clamp(top + (bottom - top) * fy + 0.5f, 0.0f, 255.0f)) << ch;
    }
    return out;
#endif
}

std::uint32_t read_frame(const Setup &s, int x, int y) {
    const std::uint32_t raw = read_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    switch (s.fpsm) {
    case PSMCT24: return raw | 0x80000000u;
    case PSMCT16: case PSMCT16S:
        return ((raw & 0x1Fu) << 3) | (((raw >> 5) & 0x1Fu) << 11) | (((raw >> 10) & 0x1Fu) << 19) | ((raw & 0x8000u) ? 0x80000000u : 0u);
    default: return raw;
    }
}

void write_frame(const Setup &s, int x, int y, std::uint32_t c, std::uint32_t mask) {
    switch (s.fpsm) {
    case PSMCT16: case PSMCT16S: {
        const std::uint32_t old = read_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        const auto pack = [](std::uint32_t v) {
            return ((v >> 3) & 0x1Fu) | (((v >> 11) & 0x1Fu) << 5) | (((v >> 19) & 0x1Fu) << 10) | ((v & 0x80000000u) ? 0x8000u : 0u);
        };
        const std::uint32_t m16 = pack(mask) | ((mask & 0x80000000u) ? 0x8000u : 0u);
        write_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), (pack(c) & ~m16) | (old & m16));
        break;
    }
    case PSMCT24: {
        const std::uint32_t old = read_pixel(PSMCT32, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        const std::uint32_t m = mask | 0xFF000000u;
        write_pixel(PSMCT32, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), (c & ~m) | (old & m));
        break;
    }
    default: {
        if (mask) {
            const std::uint32_t old = read_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            c = (c & ~mask) | (old & mask);
        }
        write_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), c);
        break;
    }
    }
}

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

// Returns what became of the pixel, for the pixel history.
const char *shade(const Setup &s, int x, int y, const Attr &at) {
    if (x < s.scax0 || x > s.scax1 || y < s.scay0 || y > s.scay1) return "outside the scissor";
    if (s.scanmsk == 2 && !(y & 1)) return "scanmsk";
    if (s.scanmsk == 3 && (y & 1)) return "scanmsk";

    const std::uint32_t zmax = z_max(s.zpsm);
    const double zf = std::clamp(at.z, 0.0, static_cast<double>(zmax));
    const std::uint32_t z = static_cast<std::uint32_t>(zf);

#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    // Nothing is written before the depth test, even when alpha fails.
    // Retain the original rejection reason when probing a pixel.
    if (!g_probe.on && s.zte && s.ztst != 1) {
        if (!s.ztst) return "depth test failed";
        const auto old = read_pixel(s.zpsm, s.zbp, s.fbw, x, y) & zmax;
        if (z < old || (s.ztst == 3 && z == old)) return "depth test failed";
    }
#endif
    int r = static_cast<int>(at.r), g = static_cast<int>(at.g), b = static_cast<int>(at.b), a = static_cast<int>(at.a);
    if (s.tme) {
        float u, v, nu = 0.0f, nv = 0.0f, q = 1.0f;
        if (s.fst) {
            u = at.s / 16.0f;
            v = at.t / 16.0f;
        } else {
            q = at.q != 0.0f ? at.q : 1.0f;
#ifdef NX_RASTER_NEON
            // One two-lane division preserves both correctly rounded quotients.
            const float32x2_t st = {at.s, at.t};
            const float32x2_t uv = vdiv_f32(st, vdup_n_f32(q));
            nu = vget_lane_f32(uv, 0);
            nv = vget_lane_f32(uv, 1);
#else
            nu = at.s / q;
            nv = at.t / q;
#endif
            u = nu * static_cast<float>(1 << s.tw);
            v = nv * static_cast<float>(1 << s.th);
        }
        const std::uint32_t t = s.mip ? sample_mip(s, u, v, nu, nv, q) : sample(s, u, v);
        const int tr = static_cast<int>(t & 0xFFu), tg = static_cast<int>((t >> 8) & 0xFFu), tb = static_cast<int>((t >> 16) & 0xFFu), ta = static_cast<int>(t >> 24);
        switch (s.tfx) {
        case 0:
            r = clamp255((tr * r) >> 7);
            g = clamp255((tg * g) >> 7);
            b = clamp255((tb * b) >> 7);
            a = s.tcc ? clamp255((ta * a) >> 7) : a;
            break;
        case 1:
            r = tr; g = tg; b = tb;
            a = s.tcc ? ta : a;
            break;
        case 2:
            r = clamp255(((tr * r) >> 7) + a);
            g = clamp255(((tg * g) >> 7) + a);
            b = clamp255(((tb * b) >> 7) + a);
            a = s.tcc ? clamp255(ta + a) : a;
            break;
        default:
            r = clamp255(((tr * r) >> 7) + a);
            g = clamp255(((tg * g) >> 7) + a);
            b = clamp255(((tb * b) >> 7) + a);
            a = s.tcc ? ta : a;
            break;
        }
    }
    if (s.fge) {
        const int f = static_cast<int>(at.f);
        const int fr = static_cast<int>(s.fogcol & 0xFFu), fg = static_cast<int>((s.fogcol >> 8) & 0xFFu), fb = static_cast<int>((s.fogcol >> 16) & 0xFFu);
        r = (f * r + (255 - f) * fr) >> 8;
        g = (f * g + (255 - f) * fg) >> 8;
        b = (f * b + (255 - f) * fb) >> 8;
    }

    bool write_fb = true, write_z = !s.zmsk, write_alpha = true;
    if (s.ate) {
        bool pass;
        const std::uint32_t av = static_cast<std::uint32_t>(a);
        switch (s.atst) {
        case 0: pass = false; break;
        case 1: pass = true; break;
        case 2: pass = av < s.aref; break;
        case 3: pass = av <= s.aref; break;
        case 4: pass = av == s.aref; break;
        case 5: pass = av >= s.aref; break;
        case 6: pass = av > s.aref; break;
        default: pass = av != s.aref; break;
        }
        if (!pass) {
            switch (s.afail) {
            case 0: return "alpha test failed, nothing written";
            case 1: write_z = false; break;
            case 2: write_fb = false; break;
            default: write_z = false; write_alpha = false; break;
            }
        }
    }

    std::uint32_t dst = 0;
    bool have_dst = false;
    if (s.date) {
        dst = read_frame(s, x, y);
        have_dst = true;
        const bool bit = (s.fpsm == PSMCT16 || s.fpsm == PSMCT16S) ? (dst & 0x80000000u) != 0 : (dst & 0x80000000u) != 0;
        if (bit != s.datm) return "destination alpha test failed";
    }

#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    if (g_probe.on && s.zte && s.ztst != 1) {
#else
    if (s.zte) {
#endif
        const std::uint32_t old = read_pixel(s.zpsm, s.zbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) & zmax;
        bool pass;
        switch (s.ztst) {
        case 0: pass = false; break;
        case 1: pass = true; break;
        case 2: pass = z >= old; break;
        default: pass = z > old; break;
        }
        if (!pass) return "depth test failed";
    }

    if (write_fb) {
        if (s.abe && (!s.pabe || (a & 0x80))) {
            if (!have_dst) dst = read_frame(s, x, y);
            const int cd[3] = {static_cast<int>(dst & 0xFFu), static_cast<int>((dst >> 8) & 0xFFu), static_cast<int>((dst >> 16) & 0xFFu)};
            const int cs[3] = {r, g, b};
            const int ad = static_cast<int>(dst >> 24);
            const int cc = s.c == 0 ? a : s.c == 1 ? ad : static_cast<int>(s.fix);
            int out[3];
            for (int i = 0; i < 3; ++i) {
                const int av = s.a == 0 ? cs[i] : s.a == 1 ? cd[i] : 0;
                const int bv = s.b == 0 ? cs[i] : s.b == 1 ? cd[i] : 0;
                const int dv = s.d == 0 ? cs[i] : s.d == 1 ? cd[i] : 0;
                const int v = (((av - bv) * cc) >> 7) + dv;
                out[i] = s.colclamp ? clamp255(v) : (v & 0xFF);
            }
            r = out[0];
            g = out[1];
            b = out[2];
        } else if (!s.colclamp) {
            r &= 0xFF;
            g &= 0xFF;
            b &= 0xFF;
        }
        std::uint32_t out_a = static_cast<std::uint32_t>(a & 0xFF);
        if (s.fba) out_a |= 0x80u;
        std::uint32_t mask = s.fbmsk;
        if (!write_alpha) mask |= 0xFF000000u;
        write_frame(s, x, y, static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) | (static_cast<std::uint32_t>(b) << 16) | (out_a << 24), mask);
    }
    if (write_z && s.zte) {
        if (s.zpsm == PSMZ24) {
            write_pixel(PSMZ24, s.zbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), z);
        } else {
            write_pixel(s.zpsm, s.zbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y), z);
        }
    }
    return write_fb ? "drawn" : "alpha test failed, depth only";
}

void plot(const Setup &s, int x, int y, const Attr &at) {
    if (g_probe.on) [[unlikely]] {
        static const char *spec = std::getenv("PS2_TRACE_PIXEL");
        static const int px = spec ? std::atoi(spec) : -1, py = spec && std::strchr(spec, ',') ? std::atoi(std::strchr(spec, ',') + 1) : -1;
        if (x == px && y == py) {
            const std::uint32_t before = read_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            const std::uint32_t zbefore = read_pixel(s.zpsm, s.zbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)) & z_max(s.zpsm);
            const char *what = shade(s, x, y, at);
            const std::uint32_t after = read_pixel(s.fpsm, s.fbp, s.fbw, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            std::fprintf(stderr, "[gs-pixel] f%llu #%llu %d,%d fbp %X psm %02X: %s | pixel %08X -> %08X | z %.1f, buffer %X | rgba %.3f,%.3f,%.3f,%.3f stq %g,%g,%g\n",
                         static_cast<unsigned long long>(g_probe.frame), static_cast<unsigned long long>(g_probe.number), x, y, s.fbp, s.fpsm, what, before, after, at.z,
                         zbefore, at.r, at.g, at.b, at.a, at.s, at.t, at.q);
            return;
        }
    }
    shade(s, x, y, at);
}

Setup make_setup(const State &st) {
    Setup s{};
    std::uint64_t attr = st.prim;
    if (!(st.prmodecont & 1u)) attr = (st.prim & 7u) | (st.prmode & ~7ull);
    s.iip = attr & 0x8u;
    s.tme = attr & 0x10u;
    s.fge = attr & 0x20u;
    s.abe = attr & 0x40u;
    s.fst = attr & 0x100u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    s.fbp = (static_cast<std::uint32_t>(c.frame) & 0x1FFu) * 32u;
    s.fbw = static_cast<std::uint32_t>(c.frame >> 16) & 0x3Fu;
    s.fpsm = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    s.fbmsk = static_cast<std::uint32_t>(c.frame >> 32);
    s.zbp = (static_cast<std::uint32_t>(c.zbuf) & 0x1FFu) * 32u;
    s.zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    s.zmsk = (c.zbuf >> 32) & 1u;
    s.ate = c.test & 1u;
    s.atst = static_cast<int>(c.test >> 1) & 7;
    s.aref = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    s.afail = static_cast<int>(c.test >> 12) & 3;
    s.date = (c.test >> 14) & 1u;
    s.datm = (c.test >> 15) & 1u;
    s.zte = (c.test >> 16) & 1u;
    s.ztst = static_cast<int>(c.test >> 17) & 3;
    s.a = static_cast<int>(c.alpha) & 3;
    s.b = static_cast<int>(c.alpha >> 2) & 3;
    s.c = static_cast<int>(c.alpha >> 4) & 3;
    s.d = static_cast<int>(c.alpha >> 6) & 3;
    s.fix = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    s.pabe = st.pabe & 1u;
    s.colclamp = st.colclamp & 1u;
    s.fba = c.fba & 1u;
    s.scax0 = static_cast<int>(c.scissor & 0x7FFu);
    s.scax1 = static_cast<int>((c.scissor >> 16) & 0x7FFu);
    s.scay0 = static_cast<int>((c.scissor >> 32) & 0x7FFu);
    s.scay1 = static_cast<int>((c.scissor >> 48) & 0x7FFu);
    s.ofx = static_cast<int>(c.xyoffset & 0xFFFFu);
    s.ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    s.tbp = static_cast<std::uint32_t>(c.tex0) & 0x3FFFu;
    s.tbw = static_cast<std::uint32_t>(c.tex0 >> 14) & 0x3Fu;
    s.tpsm = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    s.tw = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u);
    s.th = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u);
    s.tcc = (c.tex0 >> 34) & 1u;
    s.tfx = static_cast<int>(c.tex0 >> 35) & 3;
    s.cpsm = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    s.csa = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    s.bilinear = (c.tex1 >> 5) & 1u;
    s.lcm = static_cast<int>(c.tex1 & 1u);
    s.mxl = std::min(static_cast<int>(c.tex1 >> 2) & 7, 6);
    s.mmag = static_cast<int>(c.tex1 >> 5) & 1;
    s.mmin = static_cast<int>(c.tex1 >> 6) & 7;
    s.lodl = static_cast<int>(c.tex1 >> 19) & 3;
    s.lodk = static_cast<float>(static_cast<std::int32_t>(static_cast<std::uint32_t>(c.tex1 >> 32) << 20) >> 20) / 16.0f;
    const bool min_linear = s.mmin == 1 || s.mmin >= 4;
    static const bool off = std::getenv("PS2_MIPMAP") && std::getenv("PS2_MIPMAP")[0] == '0';  // as in gpu.cpp make_mip
    s.mip = !off && (s.mmag != static_cast<int>(min_linear) || (s.mxl > 0 && s.mmin >= 2));
    mip_levels(c, s.lbp, s.lbw);
    s.wms = static_cast<int>(c.clamp) & 3;
    s.wmt = static_cast<int>(c.clamp >> 2) & 3;
    s.minu = static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu;
    s.maxu = static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu;
    s.minv = static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu;
    s.maxv = static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu;
    s.ta0 = static_cast<std::uint32_t>(st.texa) & 0xFFu;
    s.aem = (st.texa >> 15) & 1u;
    s.ta1 = static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu;
    s.fogcol = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    s.scanmsk = static_cast<int>(st.scanmsk) & 3;
    s.clut = st.clut;
    return s;
}

Attr attr_of(const Setup &s, const Vertex &v) {
    Attr a;
    a.r = v.r;
    a.g = v.g;
    a.b = v.b;
    a.a = v.a;
    if (s.fst) {
        a.s = static_cast<float>(v.u);
        a.t = static_cast<float>(v.v);
        a.q = 1.0f;
    } else {
        a.s = v.s;
        a.t = v.t;
        a.q = v.q;
    }
    a.f = v.f;
    a.z = static_cast<double>(v.z);
    return a;
}

// Colour, fog and depth are the first vertex's value plus the weighted differences to the others, so a value that is the
// same at all three vertices (flat shading, one colour, no fog) comes out exactly, as on the GS. Summing a*wa + b*wb + c*wc
// instead gives 254.99 for 255 now and then, which truncates to 254: God of War II counts its shadow volumes with +1 and -1
// (0x01 and 0xFF) colours added into the green channel, and those slips left dots in every shadow.
Attr lerp3(const Attr &a, const Attr &b, const Attr &c, float wa, float wb, float wc) {
    Attr r;
    r.r = a.r + (b.r - a.r) * wb + (c.r - a.r) * wc;
    r.g = a.g + (b.g - a.g) * wb + (c.g - a.g) * wc;
    r.b = a.b + (b.b - a.b) * wb + (c.b - a.b) * wc;
    r.a = a.a + (b.a - a.a) * wb + (c.a - a.a) * wc;
    r.s = a.s * wa + b.s * wb + c.s * wc;
    r.t = a.t * wa + b.t * wb + c.t * wc;
    r.q = a.q * wa + b.q * wb + c.q * wc;
    r.f = a.f + (b.f - a.f) * wb + (c.f - a.f) * wc;
    r.z = a.z + (b.z - a.z) * wb + (c.z - a.z) * wc;
    return r;
}

#ifdef NX_RASTER_NEON
// Repeat addressing, level zero. The other levels and filters use the
// regular sampler, with the same LOD decision in either case.
unsigned sample_rgba(const Setup &s, float u, float v, float nu, float nv, float q) {
    const Pick p = s.mip ? pick_level(s, q) : Pick{0, 0.f, s.bilinear};
    if (p.level || p.frac > 0.f || !p.linear || s.wms || s.wmt)
        return sample_picked(s, u, v, nu, nv, p);
    u -= .5f;
    v -= .5f;
    const int x = int(std::floor(u)), y = int(std::floor(v));
    const float fx = u - float(x), fy = v - float(y);
    const unsigned mx = (1u << s.tw) - 1, my = (1u << s.th) - 1;
    const unsigned l = unsigned(x) & mx, t = unsigned(y) & my;
    // Zero-weight neighbours must not become extra cache dependencies.
    const unsigned r = (l + (fx != 0.f)) & mx, b = (t + (fy != 0.f)) & my;
    const auto texel = [&](unsigned tx, unsigned ty) { return read_pixel(PSMCT32, s.tbp, s.tbw, tx, ty); };
    const auto c00 = texel(l, t), c10 = texel(r, t), c01 = texel(l, b), c11 = texel(r, b);
    return filter_rgba(c00, c10, c01, c11, fx, fy);
}

// The keyboard stretches eight texels over hundreds of pixels. Reuse just
// the last four decoded taps, never the interpolated colour or background.
// Limit reuse to textures above both writable surfaces, without VRAM wrap.
bool separate_strip_texture(const Setup &s, int maxx, int maxy) {
    const unsigned stride = std::max(1u, s.fbw);
    const auto end = [&](unsigned bp, unsigned page_height) {
        return bp + 32 * ((maxy / page_height) * stride + maxx / 64 + 1);
    };
    const unsigned rows = ((1u << s.th) - 1) / 64;
    return s.tbp >= end(s.fbp, 32) && s.tbp >= end(s.zbp, 64) &&
           s.tbp + 32 * (rows * std::max(1u, s.tbw / 2) + 1) <= kMemorySize / 256;
}

struct StripTaps {
    unsigned key = ~0u;
    float32x4_t a, dx, b, dy;

    unsigned sample(const Setup &s, float u, float v, int height) {
        u -= .5f;
        v -= .5f;
        const int x = int(std::floor(u)), y = int(std::floor(v));
        const float fx = u - float(x), fy = v - float(y);
        const unsigned l = std::clamp(x, 0, 7), r = std::clamp(x + (fx != 0.f), 0, 7);
        const unsigned t = std::clamp(y, 0, height - 1), d = std::clamp(y + (fy != 0.f), 0, height - 1);
        const unsigned id = l | (r << 3) | (t << 6) | (d << 16);
        if (key != id) {
            key = id;
            const auto tap = [&](unsigned tx, unsigned ty) {
                return rgba_lanes(s.clut[read_pixel(PSMT8, s.tbp, s.tbw, tx, ty)]);
            };
            a = tap(l, t);
            dx = l == r ? vdupq_n_f32(0.f) : tap(r, t) - a;
            b = t == d ? a : tap(l, d);
            dy = t == d ? dx : l == r ? vdupq_n_f32(0.f) : tap(r, d) - b;
        }
        const auto top = a + dx * fx, bottom = b + dy * fx;
        return pack_lanes(top + (bottom - top) * fy);
    }
};

unsigned strip_blend(unsigned rgba, unsigned dst, bool clamp) {
    const auto unpack = [](unsigned c) {
        return vreinterpret_s16_u16(vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(c)))));
    };
    const auto bg = unpack(dst), diff = vsub_s16(unpack(rgba), bg);
    // Signed widening keeps (src - dst) * alpha exact even above 128.
    const auto scaled = vshrn_n_s32(vmull_n_s16(diff, rgba >> 24), 7);
    const auto out = vset_lane_s16(rgba >> 24, vadd_s16(bg, scaled), 3);
    const auto pair = vcombine_s16(out, out);
    const auto bytes = clamp ? vqmovun_s16(pair) : vreinterpret_u8_s8(vmovn_s16(pair));
    return vget_lane_u32(vreinterpret_u32_u8(bytes), 0);
}

// ALPHA 0x58 adds the source scaled by destination alpha to the
// destination. GS alpha uses 128 for unity and may be larger than that.
enum class AddPass { none, vertex, textured };
inline unsigned add_to_frame(uint16x4_t src, unsigned dst) {
    const auto bg = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(dst))));
    const auto rgb = vsra_n_u16(bg, vmul_n_u16(src, dst >> 24), 7);
    const auto out = vset_lane_u16(vget_lane_u16(src, 3), rgb, 3);
    return vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(out, out))), 0);
}

// Keep coverage, interpolation and the order of writes common to all paths.
template<bool strip = false, bool gouraud = false, AddPass additive = AddPass::none>
void triangle_rgba(const Setup &s, const Attr &a, const Attr &b, const Attr &c,
                   float x0, float y0, float x1, float y1, float x2, float y2,
                   int minx, int maxx, int miny, int maxy, float inv, float sg) {
    const auto inclusive = [sg](float dx, float dy) {
        return dx * sg > 0.f || (dx == 0.f && dy * sg > 0.f);
    };
    const bool in0 = inclusive(y1 - y2, x2 - x1), in1 = inclusive(y2 - y0, x0 - x2), in2 = inclusive(y0 - y1, x1 - x0);
    const auto covered = [sg](float32x4_t edge, bool include) {
        return include ? vcgezq_f32(edge * sg) : vcgtzq_f32(edge * sg);
    };
    const int width = 1 << s.tw, height = 1 << s.th;
    const uint16x4_t tint = {std::uint16_t(a.r), std::uint16_t(a.g), std::uint16_t(a.b), std::uint16_t(a.a)};
    const float32x4_t base = {a.r, a.g, a.b, a.a};
    const auto db = float32x4_t{b.r, b.g, b.b, b.a} - base;
    const auto dc = float32x4_t{c.r, c.g, c.b, c.a} - base;
    const bool direct = a.r == 128 && a.g == 128 && a.b == 128 && a.a == 128;
    const unsigned alpha_min = s.ate ? s.aref : 0;
    const unsigned alpha_bit = s.fba ? 0x80000000u : 0;
    StripTaps taps;
    const unsigned flat_z = std::uint32_t(std::clamp(a.z, 0., 65535.));
    const uint32x4_t bits = {1, 2, 4, 8};
    const float32x4_t start = {float(minx), float(minx + 1), float(minx + 2), float(minx + 3)};
    for (int y = miny; y <= maxy; ++y) {
        const float py = float(y);
        auto px = start;
        for (int x = minx; x <= maxx; x += 4, px += 4.f) {
            // Same expressions as the scalar test. Incrementing the
            // edges instead would accumulate error at shared boundaries.
            const auto e0 = (x1 - px) * (y2 - py) - (x2 - px) * (y1 - py);
            const auto e1 = (x2 - px) * (y0 - py) - (x0 - px) * (y2 - py);
            const auto e2 = (x0 - px) * (y1 - py) - (x1 - px) * (y0 - py);
            const auto inside = covered(e0, in0) & covered(e1, in1) & covered(e2, in2);
            unsigned mask = vaddvq_u32(inside & bits);
            if (!mask) continue;
            const auto w0 = e0 * inv, w1 = e1 * inv, w2 = 1.f - w0 - w1;
            for (; mask; mask &= mask - 1) {
                const int lane = __builtin_ctz(mask), col = x + lane;
                if (col > maxx) break;
                const float wb = w1[lane], wc = w2[lane];
                unsigned z = flat_z;
                if constexpr (!strip) {
                    const double zf = a.z + (b.z - a.z) * wb + (c.z - a.z) * wc;
                    z = std::uint32_t(std::clamp(zf, 0., 65535.));
                    if (z < read_pixel(PSMZ16S, s.zbp, s.fbw, col, y)) continue;
                }
                if constexpr (additive == AddPass::vertex) {
                    const auto src = vmovn_u32(vcvtq_u32_f32(base + db * wb + dc * wc));
                    const auto dst = read_pixel(PSMCT32, s.fbp, s.fbw, col, y);
                    write_pixel(PSMCT32, s.fbp, s.fbw, col, y, add_to_frame(src, dst) | alpha_bit);
                    continue;
                }
                const float wa = w0[lane];
                const float q0 = a.q * wa + b.q * wb + c.q * wc;
                const float q = q0 != 0.f ? q0 : 1.f;
                const float32x2_t st = {a.s * wa + b.s * wb + c.s * wc, a.t * wa + b.t * wb + c.t * wc};
                const auto uv = vdiv_f32(st, vdup_n_f32(q));
                const float u = uv[0] * width, v = uv[1] * height;
                unsigned rgba;
                if constexpr (additive == AddPass::textured) {
                    const auto texel = sample_with(s, u, v, true);
                    const auto src = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(texel))));
                    const auto dst = read_pixel(PSMCT32, s.fbp, s.fbw, col, y);
                    rgba = add_to_frame(src, dst);
                } else if constexpr (strip) rgba = taps.sample(s, u, v, height);
                else rgba = sample_rgba(s, u, v, uv[0], uv[1], q);
                if (additive == AddPass::none && (gouraud || !direct)) {
                    // Same difference form and truncation as lerp3 + plot.
                    // Do the four channels together only after depth passes.
                    auto color = tint;
                    if constexpr (gouraud)
                        color = vmovn_u32(vcvtq_u32_f32(base + db * wb + dc * wc));
                    const auto channels = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(rgba))));
                    const auto mul = vmul_u16(channels, color);
                    rgba = vget_lane_u32(vreinterpret_u32_u8(vqshrn_n_u16(vcombine_u16(mul, mul), 7)), 0);
                }
                if constexpr (strip) {
                    const auto dst = read_pixel(PSMCT32, s.fbp, s.fbw, col, y);
                    rgba = strip_blend(rgba, dst, s.colclamp);
                } else if ((rgba >> 24) < alpha_min) continue;
                write_pixel(PSMCT32, s.fbp, s.fbw, col, y, rgba | alpha_bit);
                write_pixel(PSMZ16S, s.zbp, s.fbw, col, y, z);
            }
        }
    }
}
#endif

void triangle(const Setup &s, const Vertex *v) {
    const float x0 = (static_cast<float>(v[0].x) - static_cast<float>(s.ofx)) / 16.0f, y0 = (static_cast<float>(v[0].y) - static_cast<float>(s.ofy)) / 16.0f;
    const float x1 = (static_cast<float>(v[1].x) - static_cast<float>(s.ofx)) / 16.0f, y1 = (static_cast<float>(v[1].y) - static_cast<float>(s.ofy)) / 16.0f;
    const float x2 = (static_cast<float>(v[2].x) - static_cast<float>(s.ofx)) / 16.0f, y2 = (static_cast<float>(v[2].y) - static_cast<float>(s.ofy)) / 16.0f;
    const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area == 0.0f) return;
    Attr a0 = attr_of(s, v[0]), a1 = attr_of(s, v[1]), a2 = attr_of(s, v[2]);
    if (!s.iip) {
        a0.r = a1.r = a2.r;
        a0.g = a1.g = a2.g;
        a0.b = a1.b = a2.b;
        a0.a = a1.a = a2.a;
    }
    const int minx = std::max(s.scax0, static_cast<int>(std::ceil(std::min({x0, x1, x2}))));
    const int maxx = std::min(s.scax1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))) - 1);
    const int miny = std::max(s.scay0, static_cast<int>(std::ceil(std::min({y0, y1, y2}))));
    const int maxy = std::min(s.scay1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))) - 1);
    if (minx > maxx || miny > maxy) return;
    const float inv = 1.0f / area;
    const float sg = area > 0.0f ? 1.0f : -1.0f;
#ifdef NX_RASTER_NEON
    if (!g_probe.on && s.abe && !s.pabe && !s.fge && s.colclamp && !s.ate && !s.date &&
        !s.scanmsk && s.a == 0 && s.b == 2 && s.c == 1 && s.d == 1 &&
        s.fpsm == PSMCT32 && !s.fbmsk && s.zte && s.ztst == 2 && s.zpsm == PSMZ16S) {
        if (!s.tme && s.zmsk) {
            triangle_rgba<false, false, AddPass::vertex>(s, a0, a1, a2, x0, y0, x1, y1, x2, y2,
                                                         minx, maxx, miny, maxy, inv, sg);
            return;
        }
        // DECAL uses the sampled RGBA unchanged. The club also uses direct
        // colour here, in which case the CLUT format has no effect.
        if (s.tme && !s.fst && !s.zmsk && s.tfx == 1 && s.tcc && s.bilinear && !s.mip &&
            (s.tpsm == PSMCT32 || ((s.tpsm == PSMT4 || s.tpsm == PSMT8) && s.cpsm == PSMCT32))) {
            triangle_rgba<false, false, AddPass::textured>(s, a0, a1, a2, x0, y0, x1, y1, x2, y2,
                                                          minx, maxx, miny, maxy, inv, sg);
            return;
        }
    }
    if (!g_probe.on && !s.iip && s.tme && !s.fst && !s.fge && s.abe && !s.pabe &&
        !s.ate && !s.date && !s.scanmsk && s.a == 0 && s.b == 1 && s.c == 0 && s.d == 1 &&
        s.fpsm == PSMCT32 && !s.fbmsk && s.tpsm == PSMT8 && s.cpsm == PSMCT32 &&
        s.tw == 3 && s.tfx == 0 && s.tcc && s.bilinear && !s.mip && s.wms == 1 && s.wmt == 1 &&
        s.zte && s.ztst == 1 && !s.zmsk && s.zpsm == PSMZ16S &&
        a0.z == a1.z && a0.z == a2.z && separate_strip_texture(s, maxx, maxy)) {
        triangle_rgba<true>(s, a0, a1, a2, x0, y0, x1, y1, x2, y2, minx, maxx, miny, maxy, inv, sg);
        return;
    }
    if (!g_probe.on && s.tme && !s.fst && !s.fge && !s.abe && !s.date && !s.scanmsk &&
        s.fpsm == PSMCT32 && !s.fbmsk && s.tpsm == PSMCT32 && s.tfx == 0 && s.tcc &&
        s.zte && s.ztst == 2 && !s.zmsk && s.zpsm == PSMZ16S &&
        (!s.ate || (s.atst == 5 && s.afail == 0))) {
        if (a0.r == a1.r && a0.r == a2.r && a0.g == a1.g && a0.g == a2.g &&
            a0.b == a1.b && a0.b == a2.b && a0.a == a1.a && a0.a == a2.a)
            triangle_rgba(s, a0, a1, a2, x0, y0, x1, y1, x2, y2, minx, maxx, miny, maxy, inv, sg);
        else
            triangle_rgba<false, true>(s, a0, a1, a2, x0, y0, x1, y1, x2, y2, minx, maxx, miny, maxy, inv, sg);
        return;
    }
#endif
    const auto edge_in = [](float e, float gx, float gy) { return e > 0.0f || (e == 0.0f && (gx > 0.0f || (gx == 0.0f && gy > 0.0f))); };
    for (int y = miny; y <= maxy; ++y) {
        const float py = static_cast<float>(y);
        for (int x = minx; x <= maxx; ++x) {
            const float px = static_cast<float>(x);
            const float e0 = (x1 - px) * (y2 - py) - (x2 - px) * (y1 - py);
            const float e1 = (x2 - px) * (y0 - py) - (x0 - px) * (y2 - py);
            const float e2 = (x0 - px) * (y1 - py) - (x1 - px) * (y0 - py);
            if (!edge_in(e0 * sg, (y1 - y2) * sg, (x2 - x1) * sg) || !edge_in(e1 * sg, (y2 - y0) * sg, (x0 - x2) * sg) ||
                !edge_in(e2 * sg, (y0 - y1) * sg, (x1 - x0) * sg))
                continue;
            const float w0 = e0 * inv;
            const float w1 = e1 * inv;
            const float w2 = 1.0f - w0 - w1;
            plot(s, x, y, lerp3(a0, a1, a2, w0, w1, w2));
        }
    }
}

#ifdef NX_RASTER_NEON
// For screen-aligned sprites only the horizontal coordinate changes across
// a row, and only the vertical one changes between rows. Cache coordinates,
// never texels, since the source and destination may alias in GS memory.
void sprite_rgba(const Setup &s, const Attr &a, const Attr &b, const Vertex &q,
                 float x0, float y0, float dx, float dy, int xlo, int xhi, int ylo, int yhi) {
    struct Axis { unsigned lo, hi; float fraction; };
    const auto axis = [&](float k, float from, float to, int size, int mode, unsigned min, unsigned max) {
        const float st = from + (to - from) * k;
        const float uv = s.fst ? st / 16.f : (st / (b.q != 0.f ? b.q : 1.f)) * float(size);
        const float pos = s.bilinear ? uv - .5f : uv;
        const int base = int(std::floor(pos));
        const float f = s.bilinear ? pos - float(base) : 0.f;
        const unsigned lo = wrap_coord(base, size, mode, min, max);
        return Axis{lo, f == 0.f ? lo : unsigned(wrap_coord(base + 1, size, mode, min, max)), f};
    };
    Axis cols[2048];
    for (int x = xlo; x <= xhi; ++x)
        cols[x] = axis((float(x) - x0) / dx, a.s, b.s, 1 << s.tw, s.wms, s.minu, s.maxu);
    const bool direct = s.tfx == 1 || (q.r == 128 && q.g == 128 && q.b == 128 && (!s.tcc || q.a == 128));
    const uint16x4_t factor = {q.r, q.g, q.b, q.a};
    for (int y = ylo; y <= yhi; ++y) {
        const Axis row = axis((float(y) - y0) / dy, a.t, b.t, 1 << s.th, s.wmt, s.minv, s.maxv);
        const auto texel = [&](unsigned u, unsigned v) {
            return read_pixel(PSMCT32, s.tbp, s.tbw, u, v);
        };
        for (int x = xlo; x <= xhi; ++x) {
            const auto col = cols[x];
            unsigned rgba = texel(col.lo, row.lo);
            if (col.lo != col.hi || row.lo != row.hi) {
                const auto tr = col.lo == col.hi ? rgba : texel(col.hi, row.lo);
                const auto bl = row.lo == row.hi ? rgba : texel(col.lo, row.hi);
                const auto br = row.lo == row.hi ? tr : col.lo == col.hi ? bl : texel(col.hi, row.hi);
                rgba = filter_rgba(rgba, tr, bl, br, col.fraction, row.fraction);
            }
            if (!direct) {
                const auto lanes = vget_low_u16(vmovl_u8(vreinterpret_u8_u32(vdup_n_u32(rgba))));
                const auto mul = vshr_n_u16(vmul_u16(lanes, factor), 7);
                rgba = vget_lane_u32(vreinterpret_u32_u8(vqmovn_u16(vcombine_u16(mul, mul))), 0);
            }
            if (!s.tcc) rgba = (rgba & 0x00ffffff) | (unsigned(q.a) << 24);
            if (s.fba) rgba |= 0x80000000u;
            if (s.fbmsk) rgba = (rgba & ~s.fbmsk) | (read_pixel(PSMCT32, s.fbp, s.fbw, x, y) & s.fbmsk);
            write_pixel(PSMCT32, s.fbp, s.fbw, x, y, rgba);
        }
    }
}
#endif

void sprite(const Setup &setup, const Vertex *v) {
#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    Setup s = setup;
    // Q is constant across the sprite. Resolve a level-zero filter once.
    if (s.tme && s.mip) {
        const auto level = pick_level(s, s.fst || v[1].q == 0.f ? 1.f : v[1].q);
        if (level.level == 0 && level.frac == 0.f) {
            s.mip = false;
            s.bilinear = level.linear;
        }
    }
#else
    const Setup &s = setup;
#endif
    const Vertex &p = v[0], &q = v[1];
    const float x0 = (static_cast<float>(p.x) - static_cast<float>(s.ofx)) / 16.0f, y0 = (static_cast<float>(p.y) - static_cast<float>(s.ofy)) / 16.0f;
    const float x1 = (static_cast<float>(q.x) - static_cast<float>(s.ofx)) / 16.0f, y1 = (static_cast<float>(q.y) - static_cast<float>(s.ofy)) / 16.0f;
    const Attr a = attr_of(s, p), b = attr_of(s, q);
    const float left = std::min(x0, x1), right = std::max(x0, x1), top = std::min(y0, y1), bottom = std::max(y0, y1);
    const int minx = std::max(s.scax0, static_cast<int>(std::ceil(left)));
    const int maxx = std::min(s.scax1, static_cast<int>(std::ceil(right)) - 1);
    const int miny = std::max(s.scay0, static_cast<int>(std::ceil(top)));
    const int maxy = std::min(s.scay1, static_cast<int>(std::ceil(bottom)) - 1);
    if (minx > maxx || miny > maxy) return;
#ifdef NX_RASTER_NEON
    if (!g_probe.on && s.tme && !s.mip && !s.abe && !s.fge && !s.date && s.scanmsk < 2 &&
        (!s.ate || s.atst == 1) && (!s.zte || (s.ztst == 1 && s.zmsk)) && s.tfx <= 1 &&
        s.fpsm == PSMCT32 && s.tpsm == PSMCT32 && maxy - miny >= 3) {
        return sprite_rgba(s, a, b, q, x0, y0, x1 - x0, y1 - y0, minx, maxx, miny, maxy);
    }
#endif
#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    // The PAL resolve samples exactly at texel centres in X, with a
    // multiple of 1/16 as its Y fraction. Keep the general path for all
    // other transforms, masks, blending and tests.
    if (!g_probe.on && s.tme && !s.fst && !s.fge && !s.abe && !s.date && !s.ate &&
        (!s.zte || (s.ztst == 1 && s.zmsk)) && s.scanmsk < 2 && !s.fba && !s.fbmsk &&
        s.fpsm == PSMCT16S && s.tpsm == PSMCT32 && s.tw == 10 && s.th == 10 &&
        s.tcc && s.tfx == 0 && s.bilinear && !s.mip && q.r == 128 && q.g == 128 && q.b == 128 && q.a == 128 &&
        x0 == -.5f && y0 == -.5f && x1 == 639.5f && y1 == 511.5f && q.q == 1.f &&
        p.s == 0.f && p.t == 0.f && q.s == .625f && q.t == .4375f &&
        (s.wms <= 1 || (s.wms == 2 && !s.minu && s.maxu >= unsigned(maxx)))) {
        const auto row = [&](int v) -> unsigned {
            if (s.wmt == 0) return unsigned(v) & 1023;
            if (s.wmt == 1) return std::clamp(v, 0, 1023);
            if (s.wmt == 2) return std::clamp(v, int(s.minv), int(s.maxv));
            return (unsigned(v) & s.minv) | s.maxv;
        };
        for (int y = miny; y <= maxy; ++y) {
            const int pos = 14*y - 1;
            pal_row(s.tbp, s.tbw, s.fbp, s.fbw, y, minx, maxx, row(pos >> 4), row((pos >> 4) + 1), pos & 15);
        }
        return;
    }
    // Untextured fills have no varying attributes. Keep the original write
    // order even for depth buffers that alias colour memory.
    // Two full-screen passes in the PAL body editor use (A-B)*C+D
    // with A == B and D == destination. Preserve RGB and still apply
    // alpha, the framebuffer mask, scanline selection and depth writes.
    const bool preserve_rgb=s.abe && (!s.pabe || (q.a & 128)) && s.a==s.b && s.d==1;
    if (!g_probe.on && !s.tme && !s.fge && (!s.abe || preserve_rgb) && !s.date && (!s.ate || s.atst == 1) &&
        (!s.zte || s.ztst == 1) && (s.fpsm == PSMCT32 || s.fpsm == PSMCT24)) {
        const auto mask=s.fbmsk | (preserve_rgb ? 0x00ffffffu : 0u);
        const std::uint32_t rgba = q.r | (q.g << 8) | (q.b << 16) | (std::uint32_t(q.a) << 24) |
                                   (s.fba ? 0x80000000u : 0u);
        const std::uint32_t z = std::min(q.z, z_max(s.zpsm));
        for (int y = miny; y <= maxy; ++y) {
            if ((s.scanmsk == 2 && !(y & 1)) || (s.scanmsk == 3 && (y & 1))) continue;
            for (int x = minx; x <= maxx; ++x) {
                if (!mask) write_pixel(s.fpsm, s.fbp, s.fbw, x, y, rgba);
                else if (mask != 0xffffffffu) write_frame(s, x, y, rgba, mask);
                if (s.zte && !s.zmsk) write_pixel(s.zpsm, s.zbp, s.fbw, x, y, z);
            }
        }
        return;
    }
#endif
    const float dx = x1 - x0, dy = y1 - y0;
    Attr at = b;
    for (int y = miny; y <= maxy; ++y) {
        const float ty = dy != 0.0f ? (static_cast<float>(y) - y0) / dy : 0.0f;
        at.t = a.t + (b.t - a.t) * ty;
        for (int x = minx; x <= maxx; ++x) {
            const float tx = dx != 0.0f ? (static_cast<float>(x) - x0) / dx : 0.0f;
            at.s = a.s + (b.s - a.s) * tx;
            at.q = s.fst ? 1.0f : b.q;
            plot(s, x, y, at);
        }
    }
}

void line(const Setup &s, const Vertex *v) {
    const float x0 = (static_cast<float>(v[0].x) - static_cast<float>(s.ofx)) / 16.0f, y0 = (static_cast<float>(v[0].y) - static_cast<float>(s.ofy)) / 16.0f;
    const float x1 = (static_cast<float>(v[1].x) - static_cast<float>(s.ofx)) / 16.0f, y1 = (static_cast<float>(v[1].y) - static_cast<float>(s.ofy)) / 16.0f;
    Attr a = attr_of(s, v[0]), b = attr_of(s, v[1]);
    if (!s.iip) a = Attr{b.r, b.g, b.b, b.a, a.s, a.t, a.q, a.f, a.z};
    const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
    for (int i = 0; i < std::max(steps, 1); ++i) {
        const float t = steps ? static_cast<float>(i) / static_cast<float>(steps) : 0.0f;
        plot(s, static_cast<int>(std::lround(x0 + (x1 - x0) * t)), static_cast<int>(std::lround(y0 + (y1 - y0) * t)),
             lerp3(a, b, b, 1.0f - t, t, 0.0f));
    }
}

}

Probe g_probe;

void reset() {}

void draw(const State &st, const Vertex *v, int count) {
#ifdef __SWITCH__
    const bool timed = switch_raster.measuring();
    const auto start = timed ? armGetSystemTick() : 0;
#endif
#if defined(__SWITCH__) || defined(PS2_TEST_NX_RASTER)
    // Consecutive strip triangles share register state. Compare every
    // input to make_setup, including the scissor of a clipped cache strip.
    // The palette itself is read live and can change between primitives.
    struct Last {
        std::uint64_t attr, scanmsk, texa, fogcol, colclamp, pabe;
        Context context;
        Setup setup;
        bool valid;
    };
    static thread_local Last last{};
    const auto attr=(st.prmodecont&1) ? st.prim : (st.prim&7)|(st.prmode&~7ull);
    const auto &ctx=st.ctx[(attr>>9)&1];
    if (!last.valid || last.attr!=attr || last.scanmsk!=st.scanmsk || last.texa!=st.texa ||
        last.fogcol!=st.fogcol || last.colclamp!=st.colclamp || last.pabe!=st.pabe ||
        std::memcmp(&ctx,&last.context,sizeof ctx)) {
        last={attr,st.scanmsk,st.texa,st.fogcol,st.colclamp,st.pabe,ctx,make_setup(st),true};
    }
    last.setup.clut=st.clut;
    const Setup &s=last.setup;
#else
    const Setup s = make_setup(st);
#endif
    switch (st.prim & 7u) {
    case 0: {
        const Attr a = attr_of(s, v[0]);
        plot(s, static_cast<int>((static_cast<float>(v[0].x) - static_cast<float>(s.ofx)) / 16.0f),
             static_cast<int>((static_cast<float>(v[0].y) - static_cast<float>(s.ofy)) / 16.0f), a);
        break;
    }
    case 1: case 2: line(s, v); break;
    case 3: case 4: case 5: if (count >= 3) triangle(s, v); break;
    case 6: sprite(s, v); break;
    default: break;
    }
#ifdef __SWITCH__
    if (timed) switch_raster.ticks += armGetSystemTick() - start;
#endif
}

}
