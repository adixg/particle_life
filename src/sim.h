// Simulation: everything that moves, eats, fights, reproduces and dies.
// No drawing happens here; this is the part to port to CUDA.
#pragma once

#include "raylib.h" // only for Vector2 and GetRandomValue

#include <vector>

// Vector maths so physics reads as one line instead of separate .x and .y
// lines. For CUDA, mark these __host__ __device__ (or write the same for float2).
inline Vector2 operator+(Vector2 a, Vector2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vector2 operator-(Vector2 a, Vector2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vector2 operator*(Vector2 v, float s) { return {v.x * s, v.y * s}; }
inline Vector2 operator/(Vector2 v, float s) { return {v.x / s, v.y / s}; }
inline Vector2& operator+=(Vector2& a, Vector2 b) { return a = a + b; }
inline Vector2& operator-=(Vector2& a, Vector2 b) { return a = a - b; }
inline float Dot(Vector2 a, Vector2 b) { return a.x * b.x + a.y * b.y; }
inline float LengthSq(Vector2 v) { return Dot(v, v); }

// ---- WORLD ----
constexpr int WIDTH = 1280;
constexpr int HEIGHT = 720;
constexpr int NUM_SPECIES = 4;          // A->B->C->D->A: each species hunts the next
constexpr int INITIAL_PARTICLES = 2000;
constexpr int MAX_PARTICLES = 10000;    // memory/performance guard, not ecology
// Particles + food + recycling pool always add up to this, so it sets how
// many particles the world can support.
constexpr double TOTAL_ENERGY_BUDGET = 115000.0;

// ---- MOVEMENT ----
constexpr float INTERACTION_RADIUS = 115.0f;
constexpr float COLLISION_RADIUS = 12.0f;
constexpr float WALL_MARGIN = 5.0f;
constexpr float WALL_RESTITUTION = 0.82f;
constexpr float SOCIAL_FORCE_SCALE = 24.0f;
constexpr float MAX_SOCIAL_ACCEL = 54.0f;
constexpr float SEPARATION_ACCEL = 135.0f;
constexpr float COLLISION_RESTITUTION = 0.72f;
constexpr float MAX_COLLISION_DELTA_V = 10.0f;
constexpr float MAX_SPEED = 95.0f;
constexpr float DAMPING = 0.60f;

// Crowd pressure stops colonies packing into motionless discs: above
// CROWD_COMFORT_NEIGHBORS within CROWD_RADIUS, particles are pushed away from
// the local crowd centre and their social attraction is weakened.
constexpr float CROWD_RADIUS = 43.0f;
constexpr int CROWD_COMFORT_NEIGHBORS = 13;
constexpr float CROWD_FULL_PRESSURE_AT = 35.0f;
constexpr float CROWD_PRESSURE_ACCEL = 82.0f;
constexpr float CROWD_COHESION_REDUCTION = 0.68f;

// Attraction between neutral partners (A/C and B/D). Strong values let them
// form mixed colonies that guard each other and freeze into standoffs; weak
// values keep colonies mostly single-species, so they keep hunting each other.
constexpr float ALLY_ATTRACTION = 0.12f;
// Rows = the particle feeling the force; columns = its neighbour.
// Positive attracts, negative repels. Hunting and fleeing are separate forces.
constexpr float SOCIAL_ATTRACTION[NUM_SPECIES][NUM_SPECIES] = {
    {0.55f, 0.06f, ALLY_ATTRACTION, 0.02f},
    {0.02f, 0.55f, 0.06f, ALLY_ATTRACTION},
    {ALLY_ATTRACTION, 0.02f, 0.55f, 0.06f},
    {0.06f, ALLY_ATTRACTION, 0.02f, 0.55f}
};

// ---- ENERGY, FOOD AND REPRODUCTION ----
// Energy is also health: a particle dies when it reaches 0.
constexpr float MAX_PARTICLE_ENERGY = 100.0f;
constexpr float INITIAL_ENERGY = 55.0f; // starts a little hungry; must fit in the budget
constexpr float METABOLIC_RATE = 0.10f;
constexpr float MOVEMENT_COST = 0.000015f; // per (speed^2) per second

// Every FOOD_SPAWN_INTERVAL seconds, the whole recycling pool is shared
// equally between FOOD_PATCHES_PER_SPAWN new patches at random spots.
constexpr float FOOD_SPAWN_INTERVAL = 2.0f;
constexpr int FOOD_PATCHES_PER_SPAWN = 5;
constexpr float FOOD_SEEK_RADIUS = 220.0f;
constexpr float FOOD_SEEK_ACCEL = 40.0f;
constexpr float FOOD_SEEK_START_ENERGY = 90.0f; // particles above this ignore food
constexpr float FOOD_HUNGER_RAMP = 40.0f;       // full hunger at 90 - 40 = 50 energy
constexpr float FOOD_CONSUMPTION_RADIUS = 28.0f;
constexpr float FOOD_INTAKE_RATE = 4.0f;

constexpr float REPRODUCTION_THRESHOLD = 86.0f;
constexpr float REPRODUCTION_COST = 48.0f; // parent pays this...
constexpr float CHILD_START_ENERGY = 34.0f; // ...child gets this; the rest is recycled
constexpr float REPRODUCTION_COOLDOWN = 8.0f;
constexpr float BIRTH_SPACING = 8.0f; // child appears this far from the parent
constexpr float BIRTH_PUSH = 9.0f;    // speed at which parent and child separate

// ---- HUNTING AND COMBAT ----
constexpr float ATTACK_RANGE = 20.0f;
constexpr float ATTACK_DRAIN = 8.0f; // energy drained per bite (at point-blank range)
constexpr float ATTACK_COOLDOWN = 0.85f;
constexpr float PREDATION_EFFICIENCY = 0.70f; // attacker keeps 70% of what it drains
constexpr float PREDATOR_CHASE_RADIUS = 150.0f;
constexpr float PREY_FLEE_RADIUS = 140.0f;
constexpr float PREDATOR_CHASE_ACCEL = 38.0f;
constexpr float PREY_FLEE_ACCEL = 55.0f;
// Predators chase harder as energy drops below this (full effort at 0).
constexpr float HUNT_HUNGER_START_ENERGY = 90.0f;
constexpr float HUNT_BASE_EFFORT = 0.40f; // fraction of chase accel when not hungry
// Tired prey flee more weakly: from this fraction at 0 energy to full at max.
constexpr float PREY_FLEE_MIN_VIGOR = 0.35f;

// ---- STATE ----
struct Particle {
    Vector2 position;
    Vector2 velocity;
    int species;
    float energy;
    float reproductionCooldown; // newborns start with a full cooldown
    float attackCooldown;
    float hitFlash;      // > 0 shortly after being bitten (drawing, combat-death stat)
};

struct FoodSource {
    Vector2 position;
    float energy; // removed once eaten
};

struct Death {
    Vector2 position;
    int species;
};

struct Stats { // totals since the last reset
    int births = 0;
    int deaths = 0;
    int combatDeaths = 0;
    int starvationDeaths = 0;
    int hits = 0;
};

struct World {
    std::vector<Particle> particles;
    std::vector<FoodSource> food;
    double recyclingPool = 0.0; // spent energy waiting to become food
    float foodTimer = 0.0f;     // seconds until the next food spawn
    Stats stats;
    std::vector<Death> deaths;  // deaths during the last step (for effects)
    float time = 0.0f;
    std::vector<Particle> next; // scratch buffers reused every step
    std::vector<int> targets;
};

// Returns false if the initial particles and food exceed TOTAL_ENERGY_BUDGET.
bool ResetWorld(World& world);
void StepWorld(World& world, float dt, bool combatEnabled);
// TOTAL_ENERGY_BUDGET minus everything accounted for; 0 when the books balance.
double EnergyError(const World& world);
void CountSpecies(const std::vector<Particle>& particles, int counts[NUM_SPECIES]);
