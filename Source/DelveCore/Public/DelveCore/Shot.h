#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/CollisionWorld.h"
#include "DelveCore/RandomStream.h"

#include <optional>
#include <vector>

namespace delve
{
// The plainest attack: one projectile, one straight line, one damage value.
struct ShotSpec
{
    double coneHalfAngleDegrees = 4.0;
    double range = 40.0;
    double projectileRadius = 0.03;
    double damage = 10.0;
};

enum class CombatEventType
{
    ShotFired,
    CreatureHit,
    ObstacleHit,
    ShotMissed, // reached its full range without touching anything

    RoundStarted,
    TurnStarted,
    ActionUsed, // amount is the action's index; everything it causes comes after
    CardDrawn, // targetId drew a card; amount is its action's index
    Moved,     // the path is in points, its length in amount
    Pushed,    // from and to; amount is damage from hitting something
    Reacted,   // targetId reduced a hit by amount
    Shielded,  // targetId gained amount shield
    Damaged,   // targetId lost amount health, after shields and reactions
    Downed,    // out of the fight, but can be helped up
    Died,
    HelpedUp,  // targetId is back with amount health
    Marked,
    Challenged, // targetId must attack sourceId if it can
    Turned,     // amount is the new facing in degrees
    CarriedShieldHit,
    CarriedShieldBroken,
    WallRaised, // targetId is the new obstacle
    WallLowered,
    HazardPlaced,
    HazardEnded,

    Analyzed, // amount is the extra share of damage
    Exploded, // amount is the radius
    Healed,   // targetId gained amount health
    Empowered,
    Rushed,
    Hidden,
    Revealed,
    Hindered,     // targetId aims and moves worse
    Lingering,    // targetId will keep losing amount per turn
    SanctuaryPlaced,
    Summoned      // targetId is the construct
};

// The resolver's only output. Playback, statistics and tests all read this list.
struct CombatEvent
{
    CombatEventType type = CombatEventType::ShotFired;
    int sourceId = kNoCreature;
    int targetId = kNoCreature; // creature or obstacle, depending on the type
    Vec3 from;
    Vec3 to;
    double amount = 0.0;
    std::vector<Vec3> points = {}; // only for Moved
};

struct AimSolution
{
    Vec3 point;
    double exposure = 0.0; // 0 to 1: how much of the target the shooter can see
};

DELVECORE_API Vec3 MuzzlePosition(const Creature& shooter);

// Picks the middle of the part of the target that isn't behind something.
// Empty when the target is fully hidden.
DELVECORE_API std::optional<AimSolution> FindAimPoint(const CollisionWorld& world, int shooterId, int targetId);

// Picks a direction inside the aim cone. Shots favor the center of the cone:
// the angle away from the aim line is spread evenly from 0 to the cone's edge.
DELVECORE_API Vec3 SampleAimCone(const Vec3& aimDirection, double halfAngleDegrees, RandomStream& random);

DELVECORE_API std::vector<CombatEvent> ResolveShot(const CollisionWorld& world, int shooterId, const Vec3& aimPoint,
    const ShotSpec& shot, RandomStream& combatRandom);
}
