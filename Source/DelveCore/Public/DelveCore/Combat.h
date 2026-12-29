#pragma once

#include "DelveCore/AimTuning.h"
#include "DelveCore/Api.h"
#include "DelveCore/Shot.h"
#include "DelveCore/Units.h"
#include "DelveCore/WalkMap.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace delve
{
inline constexpr int kPartyTeam = 0;
inline constexpr int kEnemyTeam = 1;
inline constexpr int kNoTeam = -1;
inline constexpr double kTurnCostPerDegree = 1.0 / 90.0; // meters of movement

struct Unit
{
    int id = kNoCreature; // also the id of its creature in the collision world
    int team = kPartyTeam;
    UnitSpec spec;
    Creature body; // where it stands, or where it fell
    double health = 0.0;
    double shield = 0.0;
    double carriedShieldHealth = 0.0;
    double facingDegrees = 0.0; // 0 is along X, turning toward Y
    double movementLeft = 0.0;
    int actionPoints = 0;
    bool standing = true;
    bool reactionReady = true;
    int markedBy = kNoCreature;
    int challengedBy = kNoCreature;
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

// These return false and change nothing when the request isn't allowed.
// A move can end in any facing for free. Without one, the unit faces the way it walked.
DELVECORE_API bool MoveUnit(CombatState& state, int unitId, const Vec3& destination, CombatEvents& events,
    std::optional<double> endFacing = std::nullopt);
DELVECORE_API bool TurnUnit(CombatState& state, int unitId, double facingDegrees, CombatEvents& events);
DELVECORE_API bool UseAction(CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target,
    CombatEvents& events);

// The winning team, or kNoTeam while both sides are standing.
DELVECORE_API int WinningTeam(const CombatState& state);

DELVECORE_API ShotSpec ShotFor(const CombatState& state, const Unit& shooter, const ActionSpec& action, int targetId);

// False when the unit has been challenged and could attack its challenger instead.
// Holds for bosses too. Only actions marked as ignoring challenges get around it.
DELVECORE_API bool IsTargetAllowed(const CombatState& state, const Unit& unit, const ActionSpec& action, int targetId);

enum class MeleeContact
{
    Blocked,
    CarriedShield, // the target's shield is in the way and takes the hit
    Body
};

DELVECORE_API MeleeContact CheckMeleeContact(const CombatState& state, const Creature& attacker, const Creature& target);

DELVECORE_API double FacingToward(const Vec3& from, const Vec3& to);

// Smallest turn between two facings, from 0 to 180.
DELVECORE_API double DegreesBetween(double a, double b);

// Distance between two bodies' edges along the ground.
DELVECORE_API double GapBetween(const Creature& a, const Creature& b);
}
