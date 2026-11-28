#include "render.h"

#include <algorithm>
#include <cmath>

// ---- LOOK ----
static const Color BACKGROUND = {5, 8, 18, 255};
static const Color FOOD_COLOR = {80, 255, 130, 255};
constexpr float FOOD_FULL_PATCH = 120.0f; // food drawn at full brightness from here up
static const Color COLORS[NUM_SPECIES] = { // A cyan, B pink, C purple, D orange
    {70, 210, 255, 255},
    {255, 75, 145, 255},
    {175, 100, 255, 255},
    {255, 185, 55, 255}
};
constexpr float BLOOM_THRESHOLD = 0.30f;  // brightness that starts to glow
constexpr float BLOOM_SPREAD = 1.0f;      // blur tap spacing (>1 causes grid artifacts)
constexpr int BLOOM_LAYERS = 2;           // glow strength
constexpr float SPARK_LIFETIME = 0.80f;   // death burst duration
constexpr int MAX_SPARK_BURSTS = 600;

// ---- STATE ----
// Particles are drawn as stamped copies of two small pre-made images, which is
// much cheaper than building circles from triangles every frame. Stamp all
// copies of one image together: switching image (or to shapes such as lines)
// forces raylib to flush its batch.
static Texture2D gGlowSprite; // soft falloff from the centre
static Texture2D gDotSprite;  // solid disc with a smooth edge
static Font gFont, gFontBold;

// Bloom: blur the bright parts of the scene at half resolution, add them back.
static Shader gBlur;
static int gBlurDirectionLoc, gBlurThresholdLoc;
static RenderTexture2D gScene, gPing, gPong;

struct SparkBurst {
    Vector2 position;
    int species;
    float age;
    float seed; // randomises spark directions
};
static std::vector<SparkBurst> gSparks;

struct PopulationHistory {
    static constexpr int SAMPLES = 240;     // 60 s at 4 samples per second
    static constexpr float INTERVAL = 0.25f;
    float counts[NUM_SPECIES][SAMPLES] = {};
    int head = 0;
    int size = 0;
    float timer = INTERVAL; // sample immediately after a reset
};
static PopulationHistory gHistory;

static const char* BLUR_SHADER = R"(#version 330
in vec2 fragTexCoord;
uniform sampler2D texture0;
uniform vec2 direction;   // texel step along the blur axis
uniform float threshold;  // 0 disables the bright-pass
out vec4 finalColor;
void main() {
    const float w[5] = float[](0.227, 0.195, 0.122, 0.054, 0.016);
    vec3 sum = vec3(0.0);
    for (int i = -4; i <= 4; ++i) {
        vec3 c = texture(texture0, fragTexCoord + direction * float(i)).rgb;
        if (threshold > 0.0)
            c *= smoothstep(threshold, threshold + 0.35, max(c.r, max(c.g, c.b)));
        sum += c * w[abs(i)];
    }
    finalColor = vec4(sum, 1.0);
})";

// ---- HELPERS ----
static Texture2D MakeSprite(float solidFraction) {
    Image image = GenImageGradientRadial(64, 64, solidFraction, WHITE, {255, 255, 255, 0});
    Texture2D sprite = LoadTextureFromImage(image);
    UnloadImage(image);
    GenTextureMipmaps(&sprite); // stays smooth when shrunk to a few pixels
    SetTextureFilter(sprite, TEXTURE_FILTER_TRILINEAR);
    return sprite;
}

static void Stamp(Texture2D sprite, Vector2 center, float radius, Color color) {
    DrawTexturePro(sprite, {0, 0, (float)sprite.width, (float)sprite.height},
                   {center.x - radius, center.y - radius, 2 * radius, 2 * radius},
                   {0, 0}, 0.0f, color);
}

static Font LoadHudFont(const char* path) {
    if (!FileExists(path)) return GetFontDefault();
    Font font = LoadFontEx(path, 40, nullptr, 0);
    SetTextureFilter(font.texture, TEXTURE_FILTER_BILINEAR);
    return font;
}

static void Text(const char* text, float x, float y, float size, Color color, bool bold = false) {
    DrawTextEx(bold ? gFontBold : gFont, text, {x, y}, size, 0.4f, color);
}

// Render textures are stored upside-down by OpenGL; this flips them back.
static void DrawRenderTexture(const RenderTexture2D& rt, Rectangle dest) {
    DrawTexturePro(rt.texture, {0, 0, (float)rt.texture.width, -(float)rt.texture.height},
                   dest, {0, 0}, 0.0f, WHITE);
}

static void BlurPass(const RenderTexture2D& src, RenderTexture2D& dst,
                     Vector2 direction, float threshold) {
    SetShaderValue(gBlur, gBlurDirectionLoc, &direction, SHADER_UNIFORM_VEC2);
    SetShaderValue(gBlur, gBlurThresholdLoc, &threshold, SHADER_UNIFORM_FLOAT);
    BeginTextureMode(dst);
    ClearBackground(BLACK);
    BeginShaderMode(gBlur);
    DrawRenderTexture(src, {0, 0, (float)dst.texture.width, (float)dst.texture.height});
    EndShaderMode();
    EndTextureMode();
}

static float Hash01(float x) {
    float s = sinf(x) * 43758.5453f;
    return s - floorf(s);
}

static float Energy01(const Particle& p) {
    return std::clamp(p.energy / MAX_PARTICLE_ENERGY, 0.0f, 1.0f);
}

// ---- SETUP ----
void InitRender() {
    gFont = LoadHudFont("/usr/share/fonts/truetype/lato/Lato-Regular.ttf");
    gFontBold = LoadHudFont("/usr/share/fonts/truetype/lato/Lato-Bold.ttf");
    gGlowSprite = MakeSprite(0.0f);
    gDotSprite = MakeSprite(0.7f);
    gBlur = LoadShaderFromMemory(nullptr, BLUR_SHADER);
    gBlurDirectionLoc = GetShaderLocation(gBlur, "direction");
    gBlurThresholdLoc = GetShaderLocation(gBlur, "threshold");
    gScene = LoadRenderTexture(WIDTH, HEIGHT);
    gPing = LoadRenderTexture(WIDTH / 2, HEIGHT / 2);
    gPong = LoadRenderTexture(WIDTH / 2, HEIGHT / 2);
    for (RenderTexture2D* rt : {&gScene, &gPing, &gPong})
        SetTextureFilter(rt->texture, TEXTURE_FILTER_BILINEAR);
    ResetRender();
}

void CloseRender() {
    for (RenderTexture2D* rt : {&gScene, &gPing, &gPong}) UnloadRenderTexture(*rt);
    UnloadShader(gBlur);
    UnloadTexture(gGlowSprite);
    UnloadTexture(gDotSprite);
    for (Font* f : {&gFont, &gFontBold})
        if (f->texture.id != GetFontDefault().texture.id) UnloadFont(*f);
}

void ResetRender() {
    gSparks.clear();
    gHistory = PopulationHistory{};
}

void UpdateRender(const World& world, float dt) {
    for (const Death& d : world.deaths) {
        if (gSparks.size() < MAX_SPARK_BURSTS)
            gSparks.push_back({d.position, d.species, 0.0f, GetRandomValue(0, 6283) / 1000.0f});
    }
    for (SparkBurst& s : gSparks) s.age += dt;
    gSparks.erase(std::remove_if(gSparks.begin(), gSparks.end(),
        [](const SparkBurst& s) { return s.age >= SPARK_LIFETIME; }), gSparks.end());

    PopulationHistory& h = gHistory;
    h.timer += dt;
    if (h.timer >= PopulationHistory::INTERVAL) {
        h.timer = 0.0f;
        int counts[NUM_SPECIES];
        CountSpecies(world.particles, counts);
        for (int s = 0; s < NUM_SPECIES; ++s) h.counts[s][h.head] = (float)counts[s];
        h.head = (h.head + 1) % PopulationHistory::SAMPLES;
        h.size = std::min(h.size + 1, PopulationHistory::SAMPLES);
    }
}

// ---- WORLD ----
static void DrawFood(const World& world) {
    BeginBlendMode(BLEND_ADDITIVE);
    for (const FoodSource& f : world.food) {
        // Size follows the square root of the amount, so big patches stand
        // out without filling the screen; small ones fade out.
        float amount = sqrtf(f.energy / FOOD_FULL_PATCH);
        float brightness = std::min(1.0f, amount);
        float pulse = 0.75f + 0.25f * sinf(world.time * 1.6f + f.position.x * 0.05f);
        Stamp(gGlowSprite, f.position, 14.0f + 16.0f * std::min(amount, 4.0f) * pulse,
              Fade(FOOD_COLOR, 0.30f * brightness));
        Stamp(gDotSprite, f.position, 2.0f + 1.6f * std::min(amount, 2.0f),
              Fade(FOOD_COLOR, 0.40f + 0.60f * brightness));
    }
    EndBlendMode();
}

// Comet tails and halos.
static void DrawGlow(const std::vector<Particle>& particles) {
    BeginBlendMode(BLEND_ADDITIVE);
    for (const Particle& p : particles) {
        float speed = sqrtf(p.velocity.x * p.velocity.x + p.velocity.y * p.velocity.y);
        if (speed <= 6.0f) continue;
        float length = std::min(speed * 0.20f, 20.0f);
        Vector2 tail = {p.position.x - p.velocity.x / speed * length,
                        p.position.y - p.velocity.y / speed * length};
        DrawLineEx(p.position, tail, 1.5f, Fade(COLORS[p.species], 0.13f + 0.17f * Energy01(p)));
    }
    for (const Particle& p : particles)
        Stamp(gGlowSprite, p.position, 9.0f, Fade(COLORS[p.species], 0.26f * Energy01(p)));
    EndBlendMode();
}

static void DrawCells(const std::vector<Particle>& particles) {
    for (const Particle& p : particles) {
        // Size and brightness both show energy: bitten or starving cells
        // shrink and dim towards the background.
        float energy = Energy01(p);
        float radius = 1.9f + 1.5f * energy;
        Stamp(gDotSprite, p.position, radius, Fade(COLORS[p.species], 0.35f + 0.65f * energy));
        Stamp(gDotSprite, p.position, radius * 0.42f, Fade(WHITE, 0.15f + 0.75f * energy));
        // White-hot flash when bitten; the bloom pass makes it flare.
        if (p.hitFlash > 0.0f)
            Stamp(gDotSprite, p.position, radius + 1.5f, Fade(WHITE, 0.9f * p.hitFlash / 0.20f));
    }
}

// Each death bursts into sparks that fly outward and slow down.
static void DrawSparks() {
    constexpr int SPARKS = 9;
    BeginBlendMode(BLEND_ADDITIVE);
    for (const SparkBurst& s : gSparks) {
        Color c = COLORS[s.species];
        float t = s.age / SPARK_LIFETIME;
        float fade = 1.0f - t;
        if (t < 0.25f)
            DrawCircleV(s.position, 3.0f + 12.0f * t, Fade(WHITE, 0.6f * (1.0f - 4.0f * t)));
        float travel = 1.0f - fade * fade;
        for (int k = 0; k < SPARKS; ++k) {
            float a = s.seed + 2.0f * PI * k / SPARKS + 0.5f * (Hash01(s.seed + k * 12.9898f) - 0.5f);
            float reach = 40.0f * (0.5f + 0.5f * Hash01(s.seed * 3.1f + k * 78.233f)) * travel;
            Vector2 dir = {cosf(a), sinf(a)};
            Vector2 head = {s.position.x + dir.x * reach, s.position.y + dir.y * reach};
            float tailLength = 1.0f + 6.0f * fade;
            DrawLineEx({head.x - dir.x * tailLength, head.y - dir.y * tailLength}, head, 1.6f,
                       Fade(c, fade));
            DrawCircleV(head, 1.1f, Fade(WHITE, 0.8f * fade));
        }
    }
    EndBlendMode();
}

// ---- STATS PANEL ----
static void DrawPanel(Rectangle r) {
    float roundness = 24.0f / std::min(r.width, r.height); // ~12 px corners
    DrawRectangleRounded(r, roundness, 8, Fade({12, 16, 30, 255}, 0.80f));
    DrawRectangleRoundedLinesEx(r, roundness, 8, 1.0f, Fade(WHITE, 0.10f));
}

static void DrawPopulationChart(Rectangle area) {
    const PopulationHistory& h = gHistory;
    constexpr int N = PopulationHistory::SAMPLES;
    DrawRectangleRounded(area, 0.15f, 6, Fade(BLACK, 0.28f));
    if (h.size < 2) return;
    float peak = 1.0f;
    for (int s = 0; s < NUM_SPECIES; ++s)
        for (int i = 0; i < h.size; ++i) peak = std::max(peak, h.counts[s][i]);
    Vector2 points[N];
    for (int s = 0; s < NUM_SPECIES; ++s) {
        for (int i = 0; i < h.size; ++i) {
            int idx = (h.head - h.size + i + N) % N;
            points[i] = {area.x + 4.0f + (area.width - 8.0f) * i / (N - 1),
                         area.y + area.height - 4.0f - (area.height - 8.0f) * h.counts[s][idx] / peak};
        }
        DrawSplineLinear(points, h.size, 1.6f, COLORS[s]);
    }
}

static void DrawHud(const World& world, const ViewOptions& view) {
    const float x = 26.0f, w = 380.0f;
    const Stats& st = world.stats;
    DrawPanel({12, 12, w + 28.0f, view.stats ? 262.0f : 190.0f});
    Text("PARTICLE LIFE", x, 22, 20, RAYWHITE, true);
    Text(TextFormat("%d FPS", GetFPS()), x + w - 50, 26, 13, Fade(LIGHTGRAY, 0.6f));
    Text(TextFormat("Population %d    Hits %d    Deaths %d",
                    (int)world.particles.size(), st.hits, st.deaths),
         x, 50, 14, Fade(LIGHTGRAY, 0.9f));

    int counts[NUM_SPECIES];
    CountSpecies(world.particles, counts);
    for (int s = 0; s < NUM_SPECIES; ++s) {
        float lx = x + s * 95.0f;
        DrawCircleV({lx + 5, 80}, 4.5f, COLORS[s]);
        Text(TextFormat("%c  %d", 'A' + s, counts[s]), lx + 15, 72, 14, RAYWHITE);
    }
    DrawPopulationChart({x, 96, w, 58});
    Text(view.combat ? "Combat on    H: stats" : "Combat OFF    H: stats",
         x, 162, 12, view.combat ? Fade(LIGHTGRAY, 0.6f) : RED);

    if (view.stats) {
        double food = 0.0;
        for (const FoodSource& f : world.food) food += f.energy;
        double error = EnergyError(world);
        const Color dim = Fade(LIGHTGRAY, 0.85f);
        Text(TextFormat("Births %d    Combat deaths %d    Starved %d",
                        st.births, st.combatDeaths, st.starvationDeaths), x, 194, 13, dim);
        Text(TextFormat("Food %.0f    Recycling pool %.0f", food, world.recyclingPool),
             x, 213, 13, dim);
        Text(TextFormat("Energy check %+.4f (should stay near 0)", error),
             x, 232, 13, fabs(error) < 0.5 ? GREEN : YELLOW);

        const char* keys = "A>B>C>D>A    C Combat   H Stats   F Food   L Bloom   "
                           "   Space Pause   R Reset";
        float keysWidth = MeasureTextEx(gFont, keys, 12, 0.4f).x;
        DrawPanel({12, (float)HEIGHT - 36, keysWidth + 24.0f, 26});
        Text(keys, 24, HEIGHT - 29, 12, Fade(RAYWHITE, 0.8f));
    }
    if (view.paused) Text("PAUSED", WIDTH - 100, 22, 18, YELLOW, true);
}

// ---- FRAME ----
void DrawFrame(const World& world, const ViewOptions& view) {
    const Rectangle screen = {0, 0, (float)WIDTH, (float)HEIGHT};
    // The world is drawn off-screen so the bloom pass can read it.
    BeginTextureMode(gScene);
    ClearBackground(BACKGROUND);
    DrawGlow(world.particles);
    if (view.food) DrawFood(world);
    DrawSparks();
    DrawCells(world.particles);
    EndTextureMode();

    if (view.bloom) {
        const float w = (float)gPing.texture.width, h = (float)gPing.texture.height;
        BlurPass(gScene, gPing, {BLOOM_SPREAD / w, 0.0f}, BLOOM_THRESHOLD);
        BlurPass(gPing, gPong, {0.0f, BLOOM_SPREAD / h}, 0.0f);
        BlurPass(gPong, gPing, {BLOOM_SPREAD / w, 0.0f}, 0.0f); // second round widens it
        BlurPass(gPing, gPong, {0.0f, BLOOM_SPREAD / h}, 0.0f);
    }

    BeginDrawing();
    ClearBackground(BLACK);
    DrawRenderTexture(gScene, screen);
    if (view.bloom) {
        BeginBlendMode(BLEND_ADDITIVE);
        for (int i = 0; i < BLOOM_LAYERS; ++i) DrawRenderTexture(gPong, screen);
        EndBlendMode();
    }
    DrawCircleGradient({WIDTH * 0.5f, HEIGHT * 0.5f}, 790.0f, // vignette
                       Fade(BLACK, 0.0f), Fade(BLACK, 0.62f));
    DrawHud(world, view);
    EndDrawing();
}
