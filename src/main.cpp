// Particle life: four species in a predator-prey cycle (A->B->C->D->A).
// sim.cpp runs the world, render.cpp draws it; this file wires them together.
#include "raylib.h"
#include "render.h"
#include "sim.h"

#include <algorithm>

int main() {
    InitWindow(WIDTH, HEIGHT, "PARTICLE LIFE | CYCLIC PREDATOR-PREY");
    SetTargetFPS(60);
    InitRender();

    World world;
    ViewOptions view;
    bool ok = ResetWorld(world); // fails if initial energy exceeds TOTAL_ENERGY_BUDGET

    while (ok && !WindowShouldClose()) {
        if (IsKeyPressed(KEY_SPACE)) view.paused = !view.paused;
        if (IsKeyPressed(KEY_C)) view.combat = !view.combat;
        if (IsKeyPressed(KEY_H)) view.stats = !view.stats;
        if (IsKeyPressed(KEY_F)) view.food = !view.food;
        if (IsKeyPressed(KEY_L)) view.bloom = !view.bloom;
        if (IsKeyPressed(KEY_R)) {
            ok = ResetWorld(world);
            ResetRender();
        }

        if (!view.paused) {
            // Cap the step so one slow frame cannot destabilise the physics.
            float dt = std::min(GetFrameTime(), 0.05f);
            StepWorld(world, dt, view.combat);
            UpdateRender(world, dt);
        }
        DrawFrame(world, view);
    }

    CloseRender();
    CloseWindow();
    return ok ? 0 : 1;
}
