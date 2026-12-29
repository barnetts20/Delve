#pragma once

#include "DelveCore/AimTuning.h"
#include "DelveCore/Api.h"
#include "DelveCore/Shot.h"
#include "DelveCore/Units.h"
#include "DelveCore/WalkMap.h"

#include <cstdint>
#include <vector>

namespace delve
{
inline constexpr int kPartyTeam = 0;
inline constexpr int kEnemyTeam = 1;
inline constexpr int kNoTeam = -1;

struct Unit
{
    int id = kNoCreature; // also the id of its creature in the collision world
    int team = kPartyTeam;
    UnitSpec spec;
    Creature body; // where it stands, or where it fell
    double health = 0.0;
    double shield = 0.0;
    double movementLeft = 0.0;
    int actionPoints = 0;
    bool standing = true;
    bool reactionReady = true;
    int markedBy = kNoCreature;
    std::vector<int> actionsUsed; // indexes of once-per-turn actions used this turn
};

struct HazardArea
{
    int ownerId = kNoCreature;
    Vec3 center;
    double radius = 0.0;
    double damage = 0.0;
    int roundsLeft = 0;
};

struct RaisedWall
{
    int ownerId = kNoCreature;
    int obstacleId = 0;
};

struct Arena
{
    WalkBounds bounds;
    std::vector<Obstacle> obstacles;
    std::vector<Vec3> partySpots;
    std::vector<Vec3> enemySpots;
};

struct CombatState
{
    CollisionWorld world; // creatures here are the ones still standing
    WalkBounds bounds;
    AimTuning aim;
    std::vector<Unit> units;
    std::vector<int> turnOrder;
    std::vector<HazardArea> hazards;
    std::vector<RaisedWall> walls;
    RandomStream random{0, StreamId::Combat};
    int turnIndex = -1;
    int round = 0;
    int nextObstacleId = 1000;
};

struct ActionTarget
{
    int unitId = kNoCreature;
    Vec3 point; // where to aim, or where to place a hazard or wall
};

using CombatEvents = std::vector<CombatEvent>;

DELVECORE_API CombatState StartCombat(const Arena& arena, const std::vector<UnitSpec>& party,
    const std::vector<UnitSpec>& enemies, const AimTuning& aim, std::uint64_t seed);

DELVECORE_API Unit* FindUnit(CombatState& state, int unitId);
DELVECORE_API const Unit* FindUnit(const CombatState& state, int unitId);

// Moves on to the next standing unit and starts its turn. Returns its id.
DELVECORE_API int StartNextTurn(CombatState& state, CombatEvents& events);

DELVECORE_API bool CanUseAction(const CombatState& state, const Unit& unit, std::size_t actionIndex);

// Both return false and change nothing when the request isn't allowed.
DELVECORE_API bool MoveUnit(CombatState& state, int unitId, const Vec3& destination, CombatEvents& events);
DELVECORE_API bool UseAction(CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target,
    CombatEvents& events);

// The winning team, or kNoTeam while both sides are standing.
DELVECORE_API int WinningTeam(const CombatState& state);

DELVECORE_API ShotSpec ShotFor(const CombatState& state, const Unit& shooter, const ActionSpec& action, int targetId);

// Distance between two bodies' edges along the ground.
DELVECORE_API double GapBetween(const Creature& a, const Creature& b);
}
