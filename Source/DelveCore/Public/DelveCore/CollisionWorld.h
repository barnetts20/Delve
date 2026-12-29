#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Vec3.h"

#include <optional>
#include <vector>

namespace delve
{
// Every creature is one upright capsule, so an animation pose can never change a hit.
struct Creature
{
    int id = 0;
    int team = 0;
    Vec3 feet;
    double radius = 0.35;
    double height = 1.8;
};

// Walls, cover and floors are boxes that can turn around the vertical axis.
struct Obstacle
{
    int id = 0;
    Vec3 center;
    Vec3 halfSize;
    double yawDegrees = 0.0;
    int ownerId = -1;         // a carried shield never blocks the creature holding it
    int letsThroughTeam = -1; // a holy barrier only stops the other side
};

enum class HitKind
{
    Creature,
    Obstacle
};

struct SweepHit
{
    HitKind kind = HitKind::Obstacle;
    int id = 0;
    double distance = 0.0;
    Vec3 position; // center of the moving sphere at the moment of contact
};

struct CollisionWorld
{
    std::vector<Creature> creatures;
    std::vector<Obstacle> obstacles;
};

inline constexpr int kNoCreature = -1;

DELVECORE_API const Creature* FindCreature(const CollisionWorld& world, int creatureId);

// Moves a sphere in a straight line and returns the first thing it touches.
// A radius of 0 is a plain ray. The direction must be normalized.
DELVECORE_API std::optional<SweepHit> SweepSphere(const CollisionWorld& world, const Vec3& start,
    const Vec3& direction, double maxDistance, double radius, int ignoreCreatureId = kNoCreature);
}
