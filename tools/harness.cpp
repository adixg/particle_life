// Headless simulation harness: runs sim.cpp without a window and prints
// population, combat, change score, mixing score and energy-books error.
// Built and run by tools/run.py, which defines SEED, DURATION_S (simulated
// seconds) and WINDOW_S (report interval).
#include "sim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

// Species-by-cell density map; change = 1 - correlation over a 10 s lag.
constexpr int CELL = 40, GX = WIDTH / CELL, GY = HEIGHT / CELL;

std::vector<double> DensityMap(const std::vector<Particle>& ps) {
    std::vector<double> v(NUM_SPECIES * GX * GY, 0.0);
    for (const Particle& p : ps) {
        int cx = std::clamp(int(p.position.x / CELL), 0, GX - 1);
        int cy = std::clamp(int(p.position.y / CELL), 0, GY - 1);
        v[(p.species * GY + cy) * GX + cx] += 1.0;
    }
    return v;
}

double Correlation(const std::vector<double>& a, const std::vector<double>& b) {
    double ma = 0, mb = 0;
    for (size_t i = 0; i < a.size(); ++i) { ma += a[i]; mb += b[i]; }
    ma /= a.size(); mb /= b.size();
    double sab = 0, saa = 0, sbb = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        sab += (a[i] - ma) * (b[i] - mb);
        saa += (a[i] - ma) * (a[i] - ma);
        sbb += (b[i] - mb) * (b[i] - mb);
    }
    return sab / std::sqrt(saa * sbb + 1e-12);
}

// Mixing: average fraction of each particle's neighbours within MIX_RADIUS
// that belong to another species. 0 = species fully separated; high = merged.
constexpr float MIX_RADIUS = 30.0f;

double MixScore(const std::vector<Particle>& ps) {
    double sum = 0;
    int counted = 0;
    for (const Particle& a : ps) {
        int near = 0, other = 0;
        for (const Particle& b : ps) {
            if (&a == &b || LengthSq(b.position - a.position) > MIX_RADIUS * MIX_RADIUS) continue;
            ++near;
            other += (b.species != a.species);
        }
        if (near > 0) { sum += double(other) / near; ++counted; }
    }
    return counted ? sum / counted : 0.0;
}

int main() {
    SetTraceLogLevel(LOG_NONE);
    setvbuf(stdout, nullptr, _IOLBF, 0); // print each report as it happens
    SetRandomSeed(SEED);
    World w;
    if (!ResetWorld(w)) {
        printf("initial particles + food exceed TOTAL_ENERGY_BUDGET\n");
        return 1;
    }
    const float dt = 1.0f / 60.0f;
    const int WINDOW = 60 * WINDOW_S, LAG = 60 * 10, STEPS = 60 * DURATION_S;
    std::vector<double> prevMap = DensityMap(w.particles);
    double changeSum = 0, mixSum = 0, worst = 0;
    int changeN = 0, minSpecies = 1 << 30;
    Stats last;
    for (int step = 1; step <= STEPS; ++step) {
        StepWorld(w, dt, true);
        worst = std::max(worst, std::fabs(EnergyError(w)));
        if (step % LAG == 0) {
            std::vector<double> map = DensityMap(w.particles);
            changeSum += 1.0 - Correlation(prevMap, map);
            mixSum += MixScore(w.particles);
            ++changeN;
            prevMap = map;
        }
        if (step % WINDOW == 0) {
            int c[NUM_SPECIES];
            CountSpecies(w.particles, c);
            for (int s = 0; s < NUM_SPECIES; ++s) minSpecies = std::min(minSpecies, c[s]);
            double energy = 0, food = 0;
            for (const Particle& p : w.particles) energy += p.energy;
            for (const FoodSource& f : w.food) food += f.energy;
            const Stats& st = w.stats;
            printf("t=%3.0f pop=%5zu [%4d %4d %4d %4d] avgE=%5.1f food=%6.0f patches=%4zu "
                   "births=%4d hits=%5d combatD=%4d starveD=%4d change=%.3f mix=%.3f\n",
                   w.time, w.particles.size(), c[0], c[1], c[2], c[3],
                   w.particles.empty() ? 0.0 : energy / w.particles.size(), food,
                   w.food.size(), st.births - last.births, st.hits - last.hits,
                   st.combatDeaths - last.combatDeaths,
                   st.starvationDeaths - last.starvationDeaths,
                   changeSum / std::max(1, changeN), mixSum / std::max(1, changeN));
            last = st;
            changeSum = 0;
            mixSum = 0;
            changeN = 0;
        }
    }
    printf("minSpecies=%d worstEnergyError=%.6f\n", minSpecies, worst);
}
