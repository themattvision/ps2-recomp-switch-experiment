#!/usr/bin/env python3
"""Aggancia sims_tocco.cpp e sims_banco.cpp al runtime (CMakeLists.txt e system.cpp). Se ci sono gia' non cambia niente."""
import pathlib
def metti(f, dopo, nuovo):
    p = pathlib.Path(f); t = p.read_text()
    if nuovo in t: return
    assert t.count(dopo) == 1, (f, dopo)
    p.write_text(t.replace(dopo, dopo + nuovo)); print("gancio", f)
def sostituisci(f, prima, nuovo):
    p = pathlib.Path(f)
    testo = p.read_text()
    if nuovo in testo:
        return
    assert testo.count(prima) == 1, (f, prima)
    p.write_text(testo.replace(prima, nuovo))
metti("CMakeLists.txt", "        runtime/src/sims_largo.cpp\n", "        runtime/src/sims_tocco.cpp\n        runtime/src/sims_banco.cpp\n")
metti("CMakeLists.txt", "        runtime/src/sims_banco.cpp\n", "        runtime/src/sims_parole.cpp\n")
metti("runtime/src/system.cpp", "    report_load();\n    time_frames();\n", "    sims_fotogramma();\n")
metti("runtime/src/system.cpp", "namespace ps2 {\n\nCpu g_cpu;\n", "void sims_fotogramma();  // sims_tocco.cpp\n")
# Chiamata di una funzione del gioco da dentro un aggancio, sullo stack del chiamante e senza interruzioni
metti("runtime/src/kernel.cpp", "bool interruptible() { return interrupts_enabled() && !g_in_handler; }\n", """
std::uint32_t guest_call(Cpu &c, std::uint32_t address, const std::uint32_t *args, int n) {  // sims_tocco.cpp
    ThreadContext saved;
    save_context(c, saved);
    const bool nested = g_in_handler;
    g_in_handler = true;
    const std::uint32_t status = c.cop0[12];
    c.cop0[12] = (status & ~0x10001u) | 0x2u;
    for (int i = 0; i < n; ++i) c.r[4 + i].sd[0] = static_cast<std::int32_t>(args[i]);
    c.r[29].sd[0] = static_cast<std::int32_t>((saved.r[29].w[0] - 0x400u) & ~15u);
    c.r[31].sd[0] = static_cast<std::int32_t>(kHandlerReturn);
    c.pc = address;
    while (!halted()) {
        c.pc &= ~kUnwind;
        if (c.pc == kHandlerReturn) break;
        if (c.budget <= 0) set_budget(c, 20000);
        dispatch(c, 0, 0);
    }
    const std::uint32_t result = c.r[2].w[0];
    load_context(c, saved);
    c.cop0[12] = status;
    g_in_handler = nested;
    return result;
}
""")

gpu = "runtime/src/gs/gpu/gpu.cpp"
metti(gpu, "constexpr std::uint32_t kDecodedOverrideWords = 28u << 20;  // allocated in g_decoded only when PS2_TEX_OVERRIDES is enabled\n",
      "std::uint32_t g_sky_offset = 0;\n")
sostituisci(gpu, """    const std::uint64_t decoded_words = static_cast<std::uint64_t>(kCachedWords) + kDecodedWords + (g_tex_overrides_enabled ? kDecodedOverrideWords : 0);
    const WGPUBufferUsage decoded_usage = WGPUBufferUsage_Storage | (g_tex_overrides_enabled ? WGPUBufferUsage_CopyDst : 0);
    g_decoded = make_buffer(decoded_words * 4, decoded_usage);  // the kept textures, then this submit's pictures (plus override space only when PS2_TEX_OVERRIDES is on)
""", """    const std::uint32_t decoded_words = kCachedWords + kDecodedWords + (g_tex_overrides_enabled ? kDecodedOverrideWords : 0);
    std::vector<std::uint32_t> sky;
    std::uint32_t sky_width = 0, sky_height = 0;
    if (const auto path = os::env("SIMS_CIELO"); !path.empty()
        && (!decode_png_rgba_ps2(path, sky_width, sky_height, sky) || sky_width != 1024 || sky_height != 512)) sky.clear();
    g_sky_offset = sky.empty() ? 0u : decoded_words;
    const WGPUBufferUsage decoded_usage = WGPUBufferUsage_Storage
        | (g_tex_overrides_enabled || g_sky_offset ? WGPUBufferUsage_CopyDst : 0);
    g_decoded = make_buffer((decoded_words + static_cast<std::uint64_t>(sky.size())) * 4, decoded_usage);
    if (g_sky_offset)
        wgpuQueueWriteBuffer(g_queue, g_decoded, static_cast<std::uint64_t>(g_sky_offset) * 4, sky.data(), sky.size() * 4);
""")
sostituisci(gpu, "        if (hw::live_display(d, words, 19)) return;",
            "        if (!g_param_records[param][19] && hw::live_display(d, words, 19)) return;")
metti(gpu, """std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {
    const DisplayOverlay &o = src.overlay;
""", """    const ps2::CieloVista cielo = g_sky_offset ? ps2::cielo_vista() : ps2::CieloVista{};
    const float *r = cielo.raggi;
""")
fine_cielo = "f2u(r[8])});\n}\n\nstd::uint32_t scale()"
inizio_cielo = "static_cast<std::uint32_t>(o.y), o.width, o.height});\n}\n\nstd::uint32_t scale()"
if fine_cielo in pathlib.Path(gpu).read_text():
    sostituisci(gpu, fine_cielo, "f2u(r[8]),\n                        f2u(cielo.ora), f2u(cielo.astro[0]), f2u(cielo.astro[1]), f2u(cielo.astro[2])});\n}\n\nstd::uint32_t scale()")
sostituisci(gpu, inizio_cielo,
            """static_cast<std::uint32_t>(o.y), o.width, o.height,
                        cielo.visibile ? g_sky_offset : 0,
                        f2u(r[0]), f2u(r[1]), f2u(r[2]), f2u(r[3]), f2u(r[4]), f2u(r[5]), f2u(r[6]), f2u(r[7]), f2u(r[8]),
                        f2u(cielo.ora), f2u(cielo.astro[0]), f2u(cielo.astro[1]), f2u(cielo.astro[2])});
}

std::uint32_t scale()""")

# Nel lotto il vetro si fonde col fondo 640x448 prima della copia PAL a 16 bit.
# Porta i raggi e la stessa ora anche al passaggio che miscela le trasparenze.
metti(gpu, "                                             alias_list, alias_serial, alias_x, alias_y, alias_w, alias_h});\n", """    if (g_sky_offset && b.fbp == 5120 && b.fpsm == 0 && b.zbp == 9600) {
        const auto cielo = ps2::cielo_vista();
        if (cielo.visibile) {
            auto &p = g_param_records[param];
            p[19] = g_sky_offset;
            for (unsigned i = 0; i < 9; ++i) p[20 + i] = f2u(cielo.raggi[i]);
            p[29] = f2u(cielo.ora);
        }
    }
""")
shader = "runtime/src/gs/gpu/gs.wgsl"
prima = """@compute @workgroup_size(8, 8)
fn display(@builtin(global_invocation_id) gid: vec3<u32>) {
"""
testo = pathlib.Path(shader).read_text()
marker = "// Proietta la sfera del cielo lungo lo stesso raggio della camera."
precedente = testo[testo.index(marker):testo.index(prima)] if marker in testo else ""
sostituisci(shader, precedente + prima, """// Proietta la sfera del cielo lungo lo stesso raggio della camera.
fn sims_sky(gid: vec2<u32>, w: u32, h: u32) -> u32 {
    let mid = vec2<f32>((f32(gid.x) + 0.5) * 2.0 / f32(w) - 1.0, 1.0 - (f32(gid.y) + 0.5) * 2.0 / f32(h));
    let front = vec3<f32>(bitcast<f32>(prm(20u)), bitcast<f32>(prm(21u)), bitcast<f32>(prm(22u)));
    let right = vec3<f32>(bitcast<f32>(prm(23u)), bitcast<f32>(prm(24u)), bitcast<f32>(prm(25u)));
    let up = vec3<f32>(bitcast<f32>(prm(26u)), bitcast<f32>(prm(27u)), bitcast<f32>(prm(28u)));
    let ray = normalize(front + mid.x * right + mid.y * up);
    let hour = bitcast<f32>(prm(29u));
    let phase = (hour - 6.0) * 0.261799388;
    let arc = sin(phase);
    let sun = vec3<f32>(cos(phase), -0.6 * arc, 0.8 * arc);
    let p = vec2<f32>(fract(atan2(ray.y, ray.x) * 0.159154943 + 0.5 + hour / 24.0) * 1024.0,
                     clamp(0.5 - asin(clamp(ray.z, -1.0, 1.0)) * 0.318309886, 0.0, 1.0) * 511.0);
    let a = vec2<u32>(floor(p));
    let b = vec2<u32>((a.x + 1u) & 1023u, min(a.y + 1u, 511u));
    let f = fract(p);
    let off = prm(19u);
    let g0 = mix(unpack4x8unorm(decoded[off + a.y * 1024u + a.x]), unpack4x8unorm(decoded[off + a.y * 1024u + b.x]), f.x);
    let g1 = mix(unpack4x8unorm(decoded[off + b.y * 1024u + a.x]), unpack4x8unorm(decoded[off + b.y * 1024u + b.x]), f.x);
    let cloud = mix(g0, g1, f.y).rgb;
    let daylight = smoothstep(-0.18, 0.22, sun.z);
    let dusk = 1.0 - smoothstep(0.01, 0.32, abs(sun.z));
    let haze = 1.0 - smoothstep(0.0, 0.88, max(ray.z, 0.0));
    let night = vec3<f32>(0.012, 0.027, 0.083) + cloud * vec3<f32>(0.055, 0.078, 0.145) * (0.32 + haze);
    var rgb = mix(night, cloud, daylight);
    let warm = mix(vec3<f32>(0.39, 0.22, 0.48), vec3<f32>(1.0, 0.47, 0.19), haze);
    rgb = mix(rgb, warm * (0.53 + 0.64 * cloud.r), dusk * (0.44 + 0.47 * haze));
    // Stelle fisse sulla volta celeste, indipendenti dalla deriva delle nuvole.
    if ((hour < 7.5 || hour > 16.5) && daylight < 1.0 && ray.z > 0.0) {
        let st = ray * 92.0;
        let cell = vec3<u32>(floor(st + vec3<f32>(100.0)));
        var seed = cell.x * 1597334677u ^ cell.y * 3812015801u ^ cell.z * 2798796415u;
        seed = (seed ^ (seed >> 16u)) * 2246822519u;
        let star = f32((seed ^ (seed >> 13u)) & 65535u) / 65535.0;
        let dist = length(fract(st) - vec3<f32>(0.5));
        rgb += vec3<f32>(0.86, 0.91, 1.0) * smoothstep(0.81, 1.0, star) * (1.0 - smoothstep(0.07, 0.28, dist)) * (1.0 - daylight) * smoothstep(0.0, 0.14, ray.z);
    }
    let dir = select(-sun, sun, sun.z >= 0.0);
    let d = length(ray - dir);
    let shine = select(vec3<f32>(0.82, 0.89, 1.0), vec3<f32>(1.0, 0.95, 0.69), sun.z >= 0.0);
    let visible = smoothstep(0.0, 0.055, abs(sun.z)) * smoothstep(-0.035, 0.0, ray.z);
    rgb += shine * visible * (0.025 / (d + 0.055)) * (1.0 - smoothstep(0.1, 0.6, d));
    rgb = mix(rgb, shine, visible * (1.0 - smoothstep(0.034, 0.039, d)));
    return pack4x8unorm(vec4<f32>(rgb, 1.0));
}

""" + prima)
if "c == 0xFFE09088u) { c = sims_sky(" in pathlib.Path(shader).read_text():
    sostituisci(shader, "c == 0xFFE09088u) { c = sims_sky(", "(c == 0xFFE09088u || (prm(0u) == 5120u && c == 0xFFE1918Eu))) { c = sims_sky(")
sostituisci(shader, """    c = c | 0xFF000000u;
    // The second read circuit""", """    c = c | 0xFF000000u;
    // Il colore uniforme di fondo del lotto. Il secondo circuito conserva il suo disegno originale.
    if (prm(19u) != 0u && (c == 0xFFE09088u || (prm(0u) == 5120u && c == 0xFFE1918Eu))) { c = sims_sky(gid.xy, w, h); }
    // The second read circuit""")
prima_vetro = "            let cd = vec3<i32>(i32(dst & 0xFFu), i32((dst >> 8u) & 0xFFu), i32((dst >> 16u) & 0xFFu));"
sostituisci(shader, prima_vetro, """            // Nel vetro conserva l'alfa di destinazione e applica il riflesso del gioco sopra al cielo.
            if (prm(19u) != 0u && (dst & 0x00F8F8F8u) == 0x00E09088u) {
                let pixel = vec2<u32>(ux, uy) * SCALE + vec2<u32>(k % SCALE, k / SCALE);
                let sky = sims_sky(pixel, 640u * SCALE, 448u * SCALE);
                dst = (dst & 0xFF000000u) | (sky & 0x00FFFFFFu);
            }
""" + prima_vetro)
# Il lotto prepara a ogni cambio di materiale le versioni 1/2, 1/4, 1/8 e 1/16.
# Se si limita MXL non occorre costruire le versioni che il disegno non leggerà.
metti(gpu, "std::uint32_t g_scale = 1, g_copy_words = 1u << 20, g_field_words = 1u << 19;\n", """
// Solo per i passaggi tra i buffer del lotto di Fuori Tutti, mai per un altro gioco.
// A 2x i campioni più fitti usano direttamente la texture principale.
static unsigned sims_livelli() {
    static const bool riduci = os::env("SIMS_MIP_LOTTO") == "1";
    return riduci ? (g_scale == 2 ? 0u : 1u) : 6u;
}
""")
metti(gpu, "    g_scale = new_scale;\n", "    g_setup_cache.generation = ~g_setup_generation;  // MXL dipende anche dalla scala\n")
metti(gpu, "        cache.mip_top = make_mip(st, attr, cache.mip);\n", """        if (cache.setup[12] == 11840 && cache.setup[14] == 0 && cache.mip_top) {
            const auto livelli = sims_livelli();
            if (cache.mip_top > livelli) {
                cache.mip[0] = livelli ? (cache.mip[0] & ~14u) | (livelli << 1) : 0u;
                cache.mip_top = livelli;
            }
        }
""")
metti(gpu, "    const std::uint32_t *setup = cache.setup;\n    const std::uint32_t flags = cache.flags;\n", """    if (prim == 6 && (flags & 2u) && (flags & 32u) && setup[5] == 0 && setup[3] == 0 && setup[14] == 0) {
        const auto livelli = sims_livelli();
        if ((livelli < 1 && setup[12] == 11840 && setup[1] == 12864) ||
            (livelli < 2 && setup[12] == 12864 && setup[1] == 13120) ||
            (livelli < 3 && setup[12] == 13120 && setup[1] == 13184) ||
            (livelli < 4 && setup[12] == 13184 && setup[1] == 13216)) return;
    }
""")
# Il lotto, interfaccia compresa, è già completo a 640×448 prima delle due
# copie PAL. Il selettore riguarda soltanto la modalità Vita di questo gioco.
metti(gpu, "DisplaySource g_last_src = {};\n", """
static DisplaySource sims_vista_diretta(const DisplaySource &pal) {
    static const bool diretta = os::env("SIMS_VISTA_DIRETTA") != "0";
    if (diretta && (pal.fbp == 0 || pal.fbp == 2560) && pal.fbw == 10 && pal.psm == 10 &&
        pal.width == 640 && pal.height == 511 && !pal.overlay.active &&
        ps2::g_schermata.load(std::memory_order_relaxed) == 1 && ps2::cielo_vista().visibile) {
        return DisplaySource{5120, 10, 0, 0, 0, 640, 448, false, {}};
    }
    return pal;
}
""")
for firma in ("bool present(const DisplaySource &src) {", "bool display(const DisplaySource &src, std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) {"):
    sostituisci(gpu, firma, firma.replace("&src", "&pal") + "\n    const DisplaySource src = sims_vista_diretta(pal);")
# Interpolazione a cadenza del display. Le due sorgenti e i vettori restano sulla GPU.
# I blocchi marcati si possono aggiornare ripetendo manda.sh.
def ritmo_blocco(file, ancora, nome, corpo):
    path = pathlib.Path(file)
    testo = path.read_text()
    inizio, fine = "// SIMS60 " + nome + " inizio\n", "// SIMS60 " + nome + " fine\n"
    blocco = inizio + corpo.strip("\n") + "\n" + fine
    if inizio in testo:
        a = testo.index(inizio)
        b = testo.index(fine, a) + len(fine)
        nuovo = testo[:a] + blocco + testo[b:]
    else:
        assert testo.count(ancora) == 1, ancora
        nuovo = testo.replace(ancora, blocco + ancora)
    if nuovo != testo: path.write_text(nuovo)

blit = "runtime/src/gs/gpu/blit.wgsl"
ritmo_blocco(blit, "@fragment\nfn fs(", "campiona", """
fn flusso(p: vec2<i32>) -> vec2<f32> {
    let c = clamp(p, vec2<i32>(0), vec2<i32>(79,55));
    let idx = arrayLength(&pixels) - 8192u + u32(c.y * 80 + c.x);
    return unpack2x16float(pixels[idx]);
}

fn intermedia(uv: vec2<f32>) -> vec3<f32> {
    let t = f32(blit.blend & 65535u) / 65535.0;
    let q = uv * vec2<f32>(80.0,56.0) - 0.5;
    let p = vec2<i32>(floor(q));
    let f = fract(q);
    let a = mix(flusso(p), flusso(p + vec2<i32>(1,0)), f.x);
    let b = mix(flusso(p + vec2<i32>(0,1)), flusso(p + vec2<i32>(1,1)), f.x);
    let moto = mix(a,b,f.y) / vec2<f32>(640.0,448.0);
    // Proteggi testi e zone immobili. Se i due campioni non corrispondono,
    // usa il fotogramma temporalmente più vicino invece di sdoppiare i contorni.
    let old = sample(blit.previous, uv - t * moto).rgb;
    let newcol = sample(blit.current, uv + (1.0 - t) * moto).rgb;
    let err = abs(old - newcol);
    let stop = smoothstep(0.13,0.32,max(max(err.r,err.g),err.b));
    return mix(old, newcol, mix(t, smoothstep(0.43,0.57,t), stop));
}
""")
metti(blit, "fn fs(in: VertexOut) -> @location(0) vec4<f32> {\n", """    if ((blit.blend & 0x80000000u) != 0u) {
        return vec4<f32>(intermedia(in.uv), 1.0);
    }
""")
# Il campo di moto occupa le ultime 4480 delle 8192 parole riservate in coda.
# I campi a 640x448 sono sempre più piccoli di 512K parole per campione.
ritmo_blocco(gpu, "void configure_surface() {\n", "stima", r"""
struct SimsRitmo {
    WGPUComputePipeline pipeline = nullptr;
    WGPUBindGroup gruppo = nullptr;
    bool attivo = false, valido = false, stima = false;
    double origine = 0, ultimo = 0;
    std::uint32_t dati[8]{};
} g_ritmo;
static bool sims_fluido() {
    static const bool on = os::env("SIMS_FLUIDO") == "1";
    return on;
}
static void sims_riparti() {
    auto &r = g_ritmo;
    r.attivo = r.valido = r.stima = false;
    r.ultimo = r.origine = 0;
    if (r.gruppo) wgpuBindGroupRelease(r.gruppo);
    r.gruppo = nullptr;
}
static bool sims_moto() {
    auto &r = g_ritmo;
    if (r.gruppo) return true;
    if (!r.pipeline) {
        static constexpr char testo[] = R"WGSL(
struct Param { w:u32, h:u32, ora:u32, prima:u32, fase:u32, sw:u32, sh:u32, op:u32 }
@group(0) @binding(0) var<storage, read_write> img: array<u32>;
@group(0) @binding(1) var<uniform> par: Param;
fn luce(base:u32, p:vec2<i32>) -> f32 {
    let xy = vec2<u32>(clamp(p,vec2<i32>(0),vec2<i32>(639,447))) * (par.w / 640u);
    let c = unpack4x8unorm(img[base + xy.y * par.w + xy.x]);
    return dot(c.rgb,vec3<f32>(0.25,0.625,0.125));
}
fn costo(c:vec2<i32>, d:vec2<i32>) -> f32 {
    let a = c - d / 2;
    let b = a + d;
    var e = 0.0;
    for (var y = -3; y <= 3; y += 3) {
        for (var x = -3; x <= 3; x += 3) {
            let k = vec2<i32>(x,y);
            e += abs(luce(par.prima,a+k) - luce(par.ora,b+k));
        }
    }
    return e + 0.006 * f32(abs(d.x)+abs(d.y));
}
@compute @workgroup_size(8,8)
fn moto(@builtin(global_invocation_id) id:vec3<u32>) {
    if (id.x >= 80u || id.y >= 56u) { return; }
    let c = vec2<i32>(id.xy) * 8 + 4;
    var d = vec2<i32>(0);
    var minimo = costo(c,d);
    let iniziale = minimo;
    if (iniziale > 0.055) {
        for (var passo = 4; passo > 0; passo /= 2) {
            let centro = d;
            for (var i = 0; i < 9; i++) {
                if (i == 4) { continue; }
                let v = centro + vec2<i32>(i % 3 - 1,i / 3 - 1) * passo;
                let e = costo(c,v);
                if (e < minimo) { minimo = e; d = v; }
            }
        }
    }
    let fiducia = smoothstep(0.12,0.55,(iniziale - minimo) / max(iniziale, 0.01));
    img[arrayLength(&img) - 8192u + id.y*80u + id.x] = pack2x16float(vec2<f32>(d) * fiducia);
}
)WGSL";
        WGPUShaderSourceWGSL wg = WGPU_SHADER_SOURCE_WGSL_INIT;
        wg.code = view(testo);
        WGPUShaderModuleDescriptor md = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        md.nextInChain = &wg.chain;
        auto modulo = wgpuDeviceCreateShaderModule(g_device, &md);
        WGPUComputePipelineDescriptor cd = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        cd.compute.module = modulo;
        cd.compute.entryPoint = view("moto");
        r.pipeline = wgpuDeviceCreateComputePipeline(g_device, &cd);
        wgpuShaderModuleRelease(modulo);
        if (!r.pipeline) return false;
    }
    auto layout = wgpuComputePipelineGetBindGroupLayout(r.pipeline, 0);
    WGPUBindGroupEntry v[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    v[0].binding = 0; v[0].buffer = g_scratch; v[0].size = WGPU_WHOLE_SIZE;
    v[1].binding = 1; v[1].buffer = g_blit_params; v[1].size = 32;
    WGPUBindGroupDescriptor gd = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    gd.layout = layout; gd.entryCount = 2; gd.entries = v;
    r.gruppo = wgpuDeviceCreateBindGroup(g_device, &gd);
    wgpuBindGroupLayoutRelease(layout);
    return r.gruppo != nullptr;
}
static double sims_ora() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
""")
metti(gpu, "void configure_surface() {\n", "    sims_riparti();\n")
metti(gpu, "void set_scale(std::uint32_t new_scale) {\n", "    sims_riparti();\n")
ritmo_blocco(gpu, "    static FakeStatus fake;\n", "sorgente", """
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
    if (sims_fluido() && src.fbp == 5120 && src.width == 640 && src.height == 448 &&
        src.psm == 0 && !src.halved && !src.overlay.active && !g_live && sims_moto()) {
        wgpuDevicePoll(g_device, false, nullptr);
        const int n = sims_prenota();
        if (n >= 0) {
            submit();
            post::drain();
            if (n < 6) sims_copia(n, blit);
            return true;
        }
    }
    if (g_ritmo.attivo) sims_ferma();
    g_ritmo.attivo = false;
#endif
""")
ritmo_blocco(gpu, "bool present_again() {\n", "schermo", """
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
void sims_poll() {
    if (g_ritmo.attivo && g_device) wgpuDevicePoll(g_device, false, nullptr);
}
#endif
""")
ritmo_blocco(gpu, "void configure_surface() {\n", "uscita", """
#if defined(__ENVIRONMENT_IPHONE_OS_VERSION_MIN_REQUIRED__)
extern "C" int sims_prenota();
extern "C" void sims_ferma();
extern "C" void sims_consegna(int, void *, void *, unsigned, unsigned, unsigned);
extern "C" void sims_completa(int, bool);
static void sims_copia(int n, const std::uint32_t *blit) {
    auto &r = g_ritmo;
    struct Slot { WGPUTexture scena = nullptr, vettori = nullptr; unsigned w = 0; };
    static Slot slot[6];
    auto &s = slot[n];
    auto crea = [](unsigned w, unsigned h, WGPUTextureFormat fmt) {
        WGPUTextureDescriptor td = WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {w,h,1};
        td.format = fmt;
        td.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
        return wgpuDeviceCreateTexture(g_device, &td);
    };
    if (s.w != blit[0]) {
        if (s.scena) wgpuTextureRelease(s.scena);
        s.scena = crea(blit[0],blit[1],WGPUTextureFormat_RGBA8Unorm);
        s.w = blit[0];
    }
    if (!s.vettori) s.vettori = crea(128,35,WGPUTextureFormat_RG16Float);
    auto enc = wgpuDeviceCreateCommandEncoder(g_device, nullptr);
    WGPUComputePassDescriptor pd = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
    auto pass = wgpuCommandEncoderBeginComputePass(enc, &pd);
    wgpuComputePassEncoderSetPipeline(pass, r.pipeline);
    wgpuComputePassEncoderSetBindGroup(pass, 0, r.gruppo, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, 10, 7, 1);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);
    auto copia = [&](WGPUTexture texture, unsigned w, unsigned h, unsigned offset) {
        WGPUTexelCopyBufferInfo src = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        src.buffer = g_scratch;
        src.layout.offset = 4ull * offset;
        src.layout.bytesPerRow = w * 4;
        src.layout.rowsPerImage = h;
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = texture;
        WGPUExtent3D size = {w,h,1};
        wgpuCommandEncoderCopyBufferToTexture(enc, &src, &dst, &size);
    };
    copia(s.scena, blit[0], blit[1], blit[2]);
    copia(s.vettori, 128,35, g_copy_words + 2*g_field_words - 8192);
    auto cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuQueueSubmit(g_queue, 1, &cmd);
    wgpuCommandBufferRelease(cmd);
    wgpuCommandEncoderRelease(enc);
    r.attivo = true;
    sims_consegna(n,wgpuTextureGetNativeMetalTexture(s.scena),wgpuTextureGetNativeMetalTexture(s.vettori),
                  blit[5],blit[6],ps2::picture_frame());
    WGPUQueueWorkDoneCallbackInfo cb = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowProcessEvents;
    cb.userdata1 = reinterpret_cast<void *>(uintptr_t(n+1));
    cb.callback = [](WGPUQueueWorkDoneStatus stato, WGPUStringView, void *p, void *) {
        sims_completa(int(reinterpret_cast<uintptr_t>(p))-1, stato == WGPUQueueWorkDoneStatus_Success);
    };
    wgpuQueueOnSubmittedWorkDone(g_queue, cb);
}
#endif
""")
