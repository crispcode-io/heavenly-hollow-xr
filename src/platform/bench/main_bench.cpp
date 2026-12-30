// Headless simulation benchmark: the game and the sand/water sim with no window, no headset
// session and no rendering, paced like the real frame loop (update -> kick the sim -> wait for
// the next frame). Runs on the PC, or on the headset from `adb shell` without anyone wearing it:
//
//   sandbox_bench [--layout 0..4] [--plot 0..3] [--hz 90] [--seconds 20] [--workers 3] [--scalar]
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include "game/game.h"

int main(int argc, char** argv) {
    int layout = 1, plot = 2, workers = 3;
    float hz = 90, seconds = 20;
    bool scalar = false;
    float creep = -1;
    int chunks = 0, pin = -1;
    for (int i = 1; i < argc; ++i) {
        auto val = [&] { return i + 1 < argc ? argv[++i] : "0"; };
        if (!std::strcmp(argv[i], "--layout")) layout = std::atoi(val());
        else if (!std::strcmp(argv[i], "--plot")) plot = std::atoi(val());
        else if (!std::strcmp(argv[i], "--hz")) hz = float(std::atof(val()));
        else if (!std::strcmp(argv[i], "--seconds")) seconds = float(std::atof(val()));
        else if (!std::strcmp(argv[i], "--workers")) workers = std::atoi(val());
        else if (!std::strcmp(argv[i], "--scalar")) scalar = true;
        else if (!std::strcmp(argv[i], "--creep")) creep = float(std::atof(val()));
        else if (!std::strcmp(argv[i], "--chunk")) chunks = std::atoi(val());   // tiles handed to a thread at a time
        else if (!std::strcmp(argv[i], "--pin")) pin = std::atoi(val());   // first core; threads take pin, pin+1, ...
    }
    if (layout < 0 || layout >= kLayoutCount) layout = 1;

    JobPool pool;
    std::vector<int> cores;
    if (pin >= 0) for (int i = 0; i < workers; ++i) cores.push_back(pin + 1 + i);
    pool.start(workers, cores);
    Game game;
    game.sim.simd = !scalar;
    if (creep >= 0) game.sim.creepMin = creep;
    if (chunks > 0) game.sim.tileChunk = chunks;
    game.freshGarden = true;
    game.setPlot(plot);
    game.init(&pool, true, Pose{vec3(0, 0.75f, 0), quat()}, GameMode::Sandbox, Layout(layout));
    game.daySpeed = 0;

    const float dt = 1.f / hz;
    AsyncTask simTask;
    bool pinned = false;
    simTask.start([&] {
        if (pin >= 0 && !pinned) { pinThisThread(pin); pinned = true; }
        game.stepSim(dt);
    });

    double step = 0, stepMax = 0, water = 0, talus = 0, shade = 0, pass[3] = {0, 0, 0}, wt = 0, st = 0, iters = 0, sub = 0, shed = 0;
    double update = 0, wait = 0;
    int n = 0, playing = 0, over = 0;
    auto next = std::chrono::steady_clock::now();
    const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(dt));
    for (int frame = 0; n < int(seconds * hz) && frame < 100000; ++frame) {
        FrameInput in;
        in.time = frame * double(dt);
        in.dt = dt;
        in.head = Pose{vec3(0, 1.2f, 0.5f), quat()};
        auto w0 = std::chrono::steady_clock::now();
        simTask.wait();
        auto w1 = std::chrono::steady_clock::now();
        Haptics hap;
        game.update(in, hap);
        auto w2 = std::chrono::steady_clock::now();
        if (game.phase == Phase::Playing && ++playing > 120) {
            const SandSim& s = game.sim;
            step += s.statStepMs; stepMax = std::max(stepMax, s.statStepMs);
            water += s.statWaterMs; talus += s.statTalusMs; shade += s.statShadeMs;
            for (int k = 0; k < 3; ++k) pass[k] += s.statPassMs[k];
            wt += s.statWaterTiles; st += s.statActiveTiles; iters += s.statTalusIters; sub += s.statSubsteps; shed += s.statShedTiles;
            update += std::chrono::duration<double, std::milli>(w2 - w1).count();
            wait += std::chrono::duration<double, std::milli>(w1 - w0).count();
            if (s.statStepMs > 1000.0 / hz) ++over;
            ++n;
        }
        // The renderer uploads the changed rows here and clears their flags.
        std::fill(game.sim.bandDirty.begin(), game.sim.bandDirty.end(), uint8_t(0));
        simTask.kick();
        // The real loop renders here; the sim has the rest of the frame.
        next += period;
        auto now = std::chrono::steady_clock::now();
        if (next < now) next = now;
        std::this_thread::sleep_until(next);
    }
    simTask.wait();
    simTask.stop();
    if (n == 0) { std::printf("bench: never reached play\n"); return 1; }
    std::printf("bench %s %s %s @ %.0f Hz, %d workers, %d cells: sim %.2f ms (max %.2f, %d of %d frames over budget) | "
                "water %.2f ms over %.0f tiles x %.1f substeps (flux %.2f, depth+erosion %.2f, wick+advect %.2f) | "
                "sand %.2f ms over %.0f tiles x %.1f passes (%.1f tiles sliding) | shade %.2f | game update %.2f\n",
                scalar ? "reference" : "fast", layoutName(Layout(layout)), Game::plotInfo(game.plot).name, hz, workers, game.sim.nx * game.sim.nz,
                step / n, stepMax, over, n, water / n, wt / n, sub / n, pass[0] / n, pass[1] / n, pass[2] / n, talus / n, st / n,
                iters / n, shed / n, shade / n, update / n);
    long long c = pool.statCaller.load(), wk = pool.statWorkers.load();
    std::printf("work share: sim thread %.0f%%, %d workers %.0f%%\n", 100.0 * c / std::max(1LL, c + wk), workers, 100.0 * wk / std::max(1LL, c + wk));
    return 0;
}
