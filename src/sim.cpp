#include "sim.h"

#include <algorithm>
#include <cmath>

// ---- HELPERS ----
static bool CanAttack(int attacker, int target) {
    return (attacker + 1) % NUM_SPECIES == target;
}

static int PredatorOf(int species) {
    return (species + NUM_SPECIES - 1) % NUM_SPECIES;
}

static float RandomAngle() {
    return GetRandomValue(0, 6283) / 1000.0f;
}

static Vector2 ClampVector(Vector2 v, float maxLength) {
    float lengthSq = LengthSq(v);
    return lengthSq > maxLength * maxLength ? v * (maxLength / sqrtf(lengthSq)) : v;
}

// The arena has walls (it does not wrap around): clamp and bounce back.
static void BounceAxis(float& position, float& velocity, float size) {
    if (position < WALL_MARGIN) {
        position = WALL_MARGIN;
        if (velocity < 0.0f) velocity *= -WALL_RESTITUTION;
    } else if (position > size - WALL_MARGIN) {
        position = size - WALL_MARGIN;
        if (velocity > 0.0f) velocity *= -WALL_RESTITUTION;
    }
}

static void BounceAtWalls(Particle& p) {
    BounceAxis(p.position.x, p.velocity.x, WIDTH);
    BounceAxis(p.position.y, p.velocity.y, HEIGHT);
}

static double UsableEnergy(const World& w) {
    double total = 0.0;
    for (const Particle& p : w.particles) total += p.energy;
    for (const FoodSource& f : w.food) total += f.energy;
    return total;
}

double EnergyError(const World& w) {
    return TOTAL_ENERGY_BUDGET - (UsableEnergy(w) + w.recyclingPool);
}

void CountSpecies(const std::vector<Particle>& particles, int counts[NUM_SPECIES]) {
    for (int s = 0; s < NUM_SPECIES; ++s) counts[s] = 0;
    for (const Particle& p : particles) ++counts[p.species];
}

// ---- SETUP ----
bool ResetWorld(World& w) {
    w = World{};
    w.particles.reserve(INITIAL_PARTICLES * 2);
    for (int i = 0; i < INITIAL_PARTICLES; ++i) {
        float angle = RandomAngle();
        float speed = GetRandomValue(200, 300) / 10.0f;
        w.particles.push_back({
            {(float)GetRandomValue(18, WIDTH - 18), (float)GetRandomValue(18, HEIGHT - 18)},
            {cosf(angle) * speed, sinf(angle) * speed},
            i % NUM_SPECIES,
            INITIAL_ENERGY,
            GetRandomValue(300, 1500) / 100.0f, // reproduction cooldown
            GetRandomValue(0, 100) / 100.0f,    // attack cooldown
            0.0f                                // hit flash
        });
    }
    w.recyclingPool = TOTAL_ENERGY_BUDGET - UsableEnergy(w);
    return w.recyclingPool >= 0.0;
}

// ---- FOOD ----
// Every FOOD_SPAWN_INTERVAL seconds, the recycling pool is emptied into
// FOOD_PATCHES_PER_SPAWN new patches at random spots, shared equally.
static void SpawnFood(World& w, float dt) {
    w.foodTimer -= dt;
    if (w.foodTimer > 0.0f) return;
    w.foodTimer += FOOD_SPAWN_INTERVAL;
    if (w.recyclingPool <= 0.0) return;
    const float share = float(w.recyclingPool / FOOD_PATCHES_PER_SPAWN);
    for (int i = 0; i < FOOD_PATCHES_PER_SPAWN; ++i) {
        w.food.push_back({{(float)GetRandomValue(24, WIDTH - 24),
                           (float)GetRandomValue(24, HEIGHT - 24)}, share});
        w.recyclingPool -= double(share);
    }
}

// Hungry particles steer towards the nearest patch in range.
static Vector2 FoodSeekingForce(const Particle& p, const std::vector<FoodSource>& food) {
    float hunger = std::clamp((FOOD_SEEK_START_ENERGY - p.energy) / FOOD_HUNGER_RAMP, 0.0f, 1.0f);
    if (hunger <= 0.01f) return {0.0f, 0.0f};
    Vector2 nearest = {0.0f, 0.0f};
    float nearestDistSq = FOOD_SEEK_RADIUS * FOOD_SEEK_RADIUS;
    for (const FoodSource& f : food) {
        Vector2 d = f.position - p.position;
        if (f.energy > 0.1f && LengthSq(d) < nearestDistSq) {
            nearestDistSq = LengthSq(d);
            nearest = d;
        }
    }
    float dist = sqrtf(LengthSq(nearest));
    if (dist < 0.001f) return {0.0f, 0.0f};
    return nearest / dist * (FOOD_SEEK_ACCEL * hunger * (1.0f - dist / FOOD_SEEK_RADIUS));
}

// Each hungry particle on a patch asks for its intake; if a patch cannot
// cover everyone, all of them get the same fraction of what they asked for.
static void FeedParticles(World& w, float dt) {
    const int n = (int)w.particles.size();
    const int fCount = (int)w.food.size();
    std::vector<int> assignedFood(n, -1);
    std::vector<float> requests(n, 0.0f);
    std::vector<float> totalDemand(fCount, 0.0f);

    for (int i = 0; i < n; ++i) {
        const Particle& p = w.particles[i];
        float room = MAX_PARTICLE_ENERGY - p.energy;
        if (p.energy <= 0.0f || room <= 0.0f) continue;
        int nearest = -1;
        float nearestDistSq = FOOD_CONSUMPTION_RADIUS * FOOD_CONSUMPTION_RADIUS;
        for (int j = 0; j < fCount; ++j) {
            float distSq = LengthSq(w.food[j].position - p.position);
            if (w.food[j].energy > 0.001f && distSq < nearestDistSq) {
                nearestDistSq = distSq;
                nearest = j;
            }
        }
        if (nearest < 0) continue;
        assignedFood[i] = nearest;
        requests[i] = std::min(FOOD_INTAKE_RATE * dt, room);
        totalDemand[nearest] += requests[i];
    }

    double taken = 0.0, given = 0.0;
    std::vector<float> fill(fCount, 0.0f); // fraction of each patch's demand met
    for (int j = 0; j < fCount; ++j) {
        if (totalDemand[j] <= 0.0f) continue;
        FoodSource& f = w.food[j];
        fill[j] = std::min(1.0f, f.energy / totalDemand[j]);
        const float before = f.energy;
        f.energy = std::max(0.0f, f.energy - totalDemand[j] * fill[j]);
        taken += double(before) - double(f.energy);
    }
    for (int i = 0; i < n; ++i) {
        if (assignedFood[i] < 0) continue;
        Particle& p = w.particles[i];
        const float before = p.energy;
        p.energy = std::min(MAX_PARTICLE_ENERGY, p.energy + requests[i] * fill[assignedFood[i]]);
        given += double(p.energy) - double(before);
    }
    w.recyclingPool += taken - given; // float rounding only; keeps the books exact

    // Remove eaten patches; any crumbs go back to the pool.
    auto eaten = std::remove_if(w.food.begin(), w.food.end(), [&](const FoodSource& f) {
        if (f.energy >= 0.05f) return false;
        w.recyclingPool += f.energy;
        return true;
    });
    w.food.erase(eaten, w.food.end());
}

// ---- MOVEMENT ----
// Reads w.particles, writes the moved particles to w.next, and records in
// w.targets the nearest prey within ATTACK_RANGE (or -1) for combat.
static void MoveParticles(World& w, float dt, bool combatEnabled) {
    const std::vector<Particle>& current = w.particles;
    const int n = (int)current.size();
    w.next.resize(n);
    w.targets.assign(n, -1);

    const float searchRadius = std::max(INTERACTION_RADIUS,
                                        std::max(PREDATOR_CHASE_RADIUS, PREY_FLEE_RADIUS));
    const float damping = expf(-DAMPING * dt);

    for (int i = 0; i < n; ++i) {
        const Particle& self = current[i];
        Vector2 socialForce = {0, 0}, separationAccel = {0, 0}, collisionDeltaV = {0, 0};
        Vector2 crowdOffset = {0, 0}, preyDirection = {0, 0}, predatorDirection = {0, 0};
        float crowdWeight = 0.0f, preyWeight = 0.0f, predatorWeight = 0.0f;
        int socialNeighbors = 0, crowdNeighbors = 0;
        float closestPreyDistSq = ATTACK_RANGE * ATTACK_RANGE;

        for (int j = 0; j < n; ++j) {
            if (i == j) continue;
            const Particle& other = current[j];
            Vector2 d = other.position - self.position;
            float distSq = LengthSq(d);
            if (distSq < 0.0001f || distSq > searchRadius * searchRadius) continue;
            float dist = sqrtf(distSq);
            Vector2 n = d / dist; // unit direction towards the neighbour

            // Hunting and fleeing react to ALL prey/predators in range,
            // weighted by (1 - d/R)^2 so far ones fade out smoothly.
            if (combatEnabled && CanAttack(self.species, other.species)) {
                if (distSq < closestPreyDistSq) {
                    closestPreyDistSq = distSq;
                    w.targets[i] = j;
                }
                if (dist < PREDATOR_CHASE_RADIUS) {
                    float weight = (1.0f - dist / PREDATOR_CHASE_RADIUS) *
                                   (1.0f - dist / PREDATOR_CHASE_RADIUS);
                    preyDirection += n * weight;
                    preyWeight += weight;
                }
            }
            if (combatEnabled && other.species == PredatorOf(self.species) &&
                dist < PREY_FLEE_RADIUS) {
                float weight = (1.0f - dist / PREY_FLEE_RADIUS) * (1.0f - dist / PREY_FLEE_RADIUS);
                predatorDirection += n * weight;
                predatorWeight += weight;
            }

            if (dist < CROWD_RADIUS) {
                ++crowdNeighbors;
                float weight = 1.0f - dist / CROWD_RADIUS;
                crowdOffset += n * weight;
                crowdWeight += weight;
            }

            // Hard collision: push apart, plus an equal-mass bounce if approaching.
            if (dist < COLLISION_RADIUS) {
                float overlap = (COLLISION_RADIUS - dist) / COLLISION_RADIUS;
                separationAccel -= n * SEPARATION_ACCEL * overlap;
                float approach = Dot(self.velocity - other.velocity, n);
                if (approach > 0.0f)
                    collisionDeltaV -= n * (0.5f * (1.0f + COLLISION_RESTITUTION) * approach);
                continue;
            }

            // Social attraction/repulsion, strongest midway through the range.
            if (dist < INTERACTION_RADIUS) {
                float t = (dist - COLLISION_RADIUS) / (INTERACTION_RADIUS - COLLISION_RADIUS);
                float strength = SOCIAL_ATTRACTION[self.species][other.species] * 4.0f * t * (1.0f - t);
                // A small repulsive shoulder just outside collision distance
                // stops particles locking into rigid hexagonal packings.
                if (dist < COLLISION_RADIUS * 2.2f) {
                    float proximity = 1.0f - (dist - COLLISION_RADIUS) / (COLLISION_RADIUS * 1.2f);
                    separationAccel -= n * 22.0f * proximity;
                }
                socialForce += n * strength;
                ++socialNeighbors;
            }
        }

        // Social force grows with the square root of the neighbour count.
        if (socialNeighbors > 0) socialForce = socialForce / sqrtf((float)socialNeighbors);
        // Crowd pressure pushes away from the local crowd centre and weakens cohesion.
        float crowd = std::clamp((crowdNeighbors - (float)CROWD_COMFORT_NEIGHBORS) /
                                 (CROWD_FULL_PRESSURE_AT - CROWD_COMFORT_NEIGHBORS), 0.0f, 1.0f);
        Vector2 crowdAccel = {0, 0};
        if (crowd > 0.0f && crowdWeight > 1.0e-5f)
            crowdAccel = crowdOffset / crowdWeight * (-CROWD_PRESSURE_ACCEL * crowd);
        float cohesion = SOCIAL_FORCE_SCALE * (1.0f - CROWD_COHESION_REDUCTION * crowd);
        Vector2 socialAccel = ClampVector(socialForce * cohesion, MAX_SOCIAL_ACCEL);
        separationAccel = ClampVector(separationAccel, 180.0f);
        collisionDeltaV = ClampVector(collisionDeltaV, MAX_COLLISION_DELTA_V);

        Vector2 foodAccel = FoodSeekingForce(self, w.food);

        // Weighted directions are normalised only once their total weight
        // exceeds 1, so dense groups cannot produce runaway forces.
        Vector2 huntAccel = {0, 0};
        if (preyWeight > 0.0f) {
            float hunger = std::clamp((HUNT_HUNGER_START_ENERGY - self.energy) /
                                      HUNT_HUNGER_START_ENERGY, 0.0f, 1.0f);
            float strength = PREDATOR_CHASE_ACCEL *
                             (HUNT_BASE_EFFORT + (1.0f - HUNT_BASE_EFFORT) * hunger) /
                             std::max(1.0f, preyWeight);
            huntAccel = preyDirection * strength;
        }
        Vector2 fleeAccel = {0, 0};
        if (predatorWeight > 0.0f) {
            float vigor = PREY_FLEE_MIN_VIGOR + (1.0f - PREY_FLEE_MIN_VIGOR) *
                          std::clamp(self.energy / MAX_PARTICLE_ENERGY, 0.0f, 1.0f);
            float strength = PREY_FLEE_ACCEL * vigor / std::max(1.0f, predatorWeight);
            fleeAccel = predatorDirection * -strength;
        }

        Particle p = self;
        p.velocity += collisionDeltaV + (socialAccel + crowdAccel + separationAccel +
                                         foodAccel + huntAccel + fleeAccel) * dt;
        p.velocity = ClampVector(p.velocity * damping, MAX_SPEED);
        p.position += p.velocity * dt;
        BounceAtWalls(p);

        float cost = (METABOLIC_RATE + MOVEMENT_COST * LengthSq(p.velocity)) * dt;
        p.energy = std::max(0.0f, p.energy - cost);
        w.recyclingPool += double(self.energy) - double(p.energy);
        p.attackCooldown = std::max(0.0f, p.attackCooldown - dt);
        p.hitFlash = std::max(0.0f, p.hitFlash - dt);
        w.next[i] = p;
    }
}

// ---- COMBAT ----
// Each attacker bites its target (from MoveParticles) and drains up to
// ATTACK_DRAIN energy. If several attackers ask for more than the prey has,
// each gets a proportional share, so particle order never matters. The
// attacker keeps PREDATION_EFFICIENCY of it; the rest is recycled.
static void ResolveCombat(World& w) {
    std::vector<Particle>& ps = w.particles;
    const int n = (int)ps.size();
    std::vector<float> request(n, 0.0f);      // what each attacker asks for
    std::vector<float> totalRequest(n, 0.0f); // what each victim is asked for

    for (int i = 0; i < n; ++i) {
        int j = w.targets[i];
        if (j < 0 || ps[i].attackCooldown > 0.0f || ps[i].energy <= 0.0f ||
            ps[j].energy <= 0.0f) continue;
        Vector2 d = ps[j].position - ps[i].position;
        float distSq = LengthSq(d);
        if (distSq > ATTACK_RANGE * ATTACK_RANGE || distSq < 0.0001f) continue;
        float dist = sqrtf(distSq);
        request[i] = ATTACK_DRAIN * (1.0f - 0.25f * dist / ATTACK_RANGE);
        totalRequest[j] += request[i];
        ps[i].attackCooldown = ATTACK_COOLDOWN;
        ++w.stats.hits;
    }

    double drained = 0.0, gained = 0.0;
    std::vector<float> fill(n, 0.0f); // fraction of each victim's requests met
    for (int j = 0; j < n; ++j) {
        if (totalRequest[j] <= 0.0f) continue;
        Particle& victim = ps[j];
        fill[j] = std::min(1.0f, victim.energy / totalRequest[j]);
        const float before = victim.energy;
        victim.energy = std::max(0.0f, victim.energy - totalRequest[j] * fill[j]);
        drained += double(before) - double(victim.energy);
        victim.hitFlash = 0.20f;
    }
    for (int i = 0; i < n; ++i) {
        int j = w.targets[i];
        // An attacker drained to zero this step cannot eat; its share is recycled.
        if (j < 0 || request[i] <= 0.0f || ps[i].energy <= 0.0f) continue;
        const float before = ps[i].energy;
        ps[i].energy = std::min(MAX_PARTICLE_ENERGY,
                                ps[i].energy + request[i] * fill[j] * PREDATION_EFFICIENCY);
        gained += double(ps[i].energy) - double(before);
    }
    w.recyclingPool += drained - gained;
}

// ---- BIRTH AND DEATH ----
static void ApplyLifeCycle(World& w, float dt) {
    std::vector<Particle> survivors, newborns;
    survivors.reserve(w.particles.size());

    for (Particle p : w.particles) {
        p.reproductionCooldown = std::max(0.0f, p.reproductionCooldown - dt);

        if (p.energy <= 0.0f) {
            ++w.stats.deaths;
            // Still flashing from a bite means it was killed, not starved.
            if (p.hitFlash > 0.0f) ++w.stats.combatDeaths;
            else ++w.stats.starvationDeaths;
            w.deaths.push_back({p.position, p.species});
            continue;
        }

        bool hasRoom = w.particles.size() + newborns.size() < (size_t)MAX_PARTICLES;
        if (hasRoom && p.energy >= REPRODUCTION_THRESHOLD &&
            p.reproductionCooldown <= 0.0f) {
            const float before = p.energy;
            p.energy -= REPRODUCTION_COST;
            p.reproductionCooldown = REPRODUCTION_COOLDOWN;

            // The child appears beside the parent and the two push apart.
            float angle = RandomAngle();
            Vector2 dir = {cosf(angle), sinf(angle)};
            Particle child = p;
            child.position += dir * BIRTH_SPACING;
            child.velocity = ClampVector(p.velocity + dir * BIRTH_PUSH, MAX_SPEED);
            p.velocity = ClampVector(p.velocity - dir * BIRTH_PUSH, MAX_SPEED);
            BounceAtWalls(child);
            child.energy = CHILD_START_ENERGY;
            child.attackCooldown = GetRandomValue(10, 80) / 100.0f;
            child.hitFlash = 0.0f;
            newborns.push_back(child);
            ++w.stats.births;
            // The parent's payment beyond the child's share is recycled.
            w.recyclingPool += double(before) - double(p.energy) - double(CHILD_START_ENERGY);
        }
        survivors.push_back(p);
    }
    survivors.insert(survivors.end(), newborns.begin(), newborns.end());
    w.particles.swap(survivors);
}

// ---- STEP ----
void StepWorld(World& w, float dt, bool combatEnabled) {
    w.time += dt;
    w.deaths.clear();
    SpawnFood(w, dt);
    MoveParticles(w, dt, combatEnabled);
    w.particles.swap(w.next);
    if (combatEnabled) ResolveCombat(w);
    FeedParticles(w, dt);
    ApplyLifeCycle(w, dt);
}
