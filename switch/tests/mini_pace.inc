// Only linked in ProvaMini.nro, never in the installable game.
double mini_cpu = 1, mini_display = 1;
unsigned mini_start = 0;
unsigned mini_sample = 0, mini_count = 1;
int mini_isolate = -1;
// Deliberately incomplete pictures in the second run. Keep packet
// processing, uploads and all game logic running. No user save is loaded.
void mini_diagnostic(std::uint64_t frame) {
    if (mini_isolate < 0 || frame < 1316 || frame > 1332) return;
    static std::uint64_t previous;
    const auto now=ps2::primitives_drawn();
    if (frame>1316)
        std::fprintf(stderr,"[isolate] %u %llu\n",unsigned(frame),static_cast<unsigned long long>(now-previous));
    previous=now;
    ps2::gs::trial::omit_draws=mini_isolate==1 && frame<1332;
}
struct MiniPress { unsigned first, duration; std::uint64_t key; };
std::vector<MiniPress> mini_pad;
struct MiniImage { unsigned frame; bool before; std::vector<std::uint32_t> pixels; };
std::vector<MiniImage> mini_images;

// Keep SD writes out of the measured intervals. Bound memory to 40 MiB.
void mini_capture(std::uint64_t frame, const std::vector<std::uint32_t> &pixels, bool before) {
    for (auto &image : mini_images)
        if (image.frame == frame && image.before == before) image.pixels = pixels;
}
void mini_save_images() {
    for (const auto &image : mini_images) {
        if (image.pixels.empty()) continue;
        char path[128];
        std::snprintf(path, sizeof(path), "%s/%s_%05u.rgba", folder, image.before ? "bare" : "mini", image.frame);
        if (auto *file = std::fopen(path, "wb")) {
            std::fwrite(image.pixels.data(), sizeof(std::uint32_t), image.pixels.size(), file);
            std::fclose(file);
        }
    }
}
void mini_options(std::vector<std::string> &args, const std::string &dir) {
    auto *cfg = std::fopen((dir + "/prova-mini.txt").c_str(), "r");
    if (!cfg) return;
    unsigned end = 0;
    if (std::fscanf(cfg, "%lf %lf %u %u", &mini_cpu, &mini_display, &mini_start, &end) != 4 ||
        !(mini_cpu >= 1 && mini_cpu <= 100 && mini_display >= 1 && mini_display <= 100)) {
        mini_cpu = mini_display = 1;
        std::fclose(cfg);
        return;
    }
    // The test runner supplies only a list of presses and capture points.
    if (end) args.insert(args.end(), {"--frames", std::to_string(end), "--frames-dir", dir, "--frame-every", "0"});
    char op[16]{}, value[64]{};
    while (std::fscanf(cfg, "%15s %63s", op, value) == 2) {
        if (!std::strcmp(op, "press")) args.insert(args.end(), {"--press", value});
        if (end==1350 && !std::strcmp(op,"isolate") && (!std::strcmp(value,"0") || !std::strcmp(value,"1")))
            mini_isolate=value[0]-'0';
        if (end && !std::strcmp(op, "sample")) {
            unsigned first, count=1;
            if (std::sscanf(value,"%u,%u",&first,&count)>=1 && count && count<=8 &&
                first && first+2ull*count <= end) {
                mini_sample=first;
                mini_count=count;
            }
        }
        if (end && !std::strcmp(op, "pad")) {
            unsigned first, duration;
            char key[12];
            if (std::sscanf(value, "%u:%11[^:]:%u", &first, key, &duration) != 3) continue;
            constexpr struct { const char *name; std::uint64_t mask; } keys[] = {
                {"A", HidNpadButton_A}, {"B", HidNpadButton_B}, {"X", HidNpadButton_X},
                {"Y", HidNpadButton_Y}, {"Plus", HidNpadButton_Plus}, {"Up", HidNpadButton_Up},
                {"Down", HidNpadButton_Down}, {"Right", HidNpadButton_Right}, {"Left", HidNpadButton_Left}
            };
            for (auto k : keys)
                if (!std::strcmp(key, k.name)) mini_pad.push_back({first, duration, k.mask});
        }
        const bool bare = !std::strcmp(op, "bare");
        if (end && (bare || !std::strcmp(op, "screen")) && mini_images.size() < 32) {
            unsigned frame;
            if (std::sscanf(value, "%u", &frame) == 1 && frame && frame <= end)
                mini_images.push_back({frame, bare, {}});
        }
        if (end && !std::strcmp(op, "shot")) args.insert(args.end(), {"--frame-at", value});
    }
    std::fclose(cfg);
    std::fprintf(stderr, "[mini] CPU %.3f, display %.3f, dal frame %u\n", mini_cpu, mini_display, mini_start);
}

Clock::time_point mini_pace(Clock::time_point start, Clock::time_point draw, Clock::time_point end,
                            std::uint64_t frame) {
    using Ms = std::chrono::duration<double, std::milli>;
    const double work = Ms(draw - start).count(), screen = Ms(end - draw).count();
    // Avoid magnifying a host stall or filesystem timeout into a long freeze.
    const double delay = frame >= mini_start ? std::min(1500., work * (mini_cpu - 1) + screen * (mini_display - 1)) : 0.;
    if (delay > 0) svcSleepThread(static_cast<std::int64_t>(delay * 1e6));
    const auto paced = Clock::now();
    static char rows[8192];
    static unsigned used = 0;
    const int n = std::snprintf(rows + used, sizeof(rows) - used, "%llu,%.4f,%.4f,%.4f\n",
        static_cast<unsigned long long>(frame), work, screen, Ms(paced - start).count());
    if (n > 0 && unsigned(n) < sizeof(rows) - used) used += unsigned(n);
    if (frame % 25 == 0 || used > sizeof(rows) - 128) {
        if (auto *f = std::fopen("sdmc:/switch/FuoriTutti/profilo-mini.csv", frame % 2000 == 25 ? "w" : "a")) {
            std::fwrite(rows, 1, used, f);
            std::fclose(f);
        }
        used = 0;
    }
    return paced;
}
