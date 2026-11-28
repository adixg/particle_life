// Drawing: particles, food, effects, bloom and the stats panel.
// Reads the World but never changes it.
#pragma once

#include "sim.h"

struct ViewOptions {
    bool food = true;
    bool bloom = true;
    bool stats = false;  // detailed stats panel
    bool paused = false;
    bool combat = true;  // shown in the panel
};

void InitRender();   // after InitWindow
void CloseRender();  // before CloseWindow
void ResetRender();  // clears effects and the population chart
void UpdateRender(const World& world, float dt); // once per simulation step
void DrawFrame(const World& world, const ViewOptions& view);
