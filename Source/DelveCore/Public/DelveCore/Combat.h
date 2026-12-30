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

struct LingeringDamage
{
    int sourceId = kNoCreature;
    double damage = 0.0;
    int turnsLeft = 0;
    DamageType type = DamageType::Plain;
};

struct Injury
{
    int sourceId = kNoCreature;
    int round = 0;
};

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
    bool hasAttacked = false; // this turn
    double armorLost = 0.0;    // eaten away this fight
    int chill = 0;             // cold hits since its last turn
    double analyzed = 0.0;     // extra share of damage from the next attack of the other side
    int analyzedBy = kNoCreature;
    bool analysisUsed = false;
    std::vector<Injury> hurtBy;
    double bonusOwed = 0.0;    // for the next attack, once the current one is over
    int pointsOwed = 0;        // action points to add next turn
    int extraReactions = 0;   // left this round
    int kills = 0;            // this fight
    bool killedNow = false;   // during the current attack
    bool pointReturned = false; // this turn
    bool overchanneled = false; // this turn
    bool struckBack = false;    // this round
    bool interposed = false;    // this round
    bool survived = false;      // this fight, like the next two
    bool caughtBreath = false;
    bool shieldReturned = false;
    int challengeRounds = 0;
    double weakened = 0.0; // share of its damage lost
    int weakenedBy = kNoCreature;
    int dazed = 0;          // action points to lose next turn
    bool wasDazed = false;  // so it can't be dazed again right away
    double exposedScale = 1.0; // damage taken, from whoever marked or suppressed it
    int exposedBy = kNoCreature;
    int streakTarget = kNoCreature;
    int streak = 0; // hits in a row on that target this turn
    int markedBy = kNoCreature;
    int challengedBy = kNoCreature;
    std::vector<int> actionsUsed; // indexes of once-per-turn actions used this turn
    std::vector<int> usesSpent;   // by action, over the whole fight
    std::vector<int> readyOnTurn; // by action, for those with a cooldown
    int turnsTaken = 0;
    std::vector<int> drawPile; // slots of the deck, the next card last

    bool hidden = false;       // the other side can't target it, but can still hit it
    double ambushScale = 1.0;  // multiplies its next attack while hidden
    double bonusDamage = 0.0;  // added to its next attack
    int hinderedBy = kNoCreature;
    double aimPenalty = 1.0;
    double moveScale = 1.0;
    std::vector<LingeringDamage> lingering;
    int maintained = -1;       // index of the action it keeps up
    int maintainedTurns = 0;   // how many more times that happens
    int summonerId = kNoCreature; // only for constructs, which wait off the field until summoned
};

struct HazardArea
{
    int ownerId = kNoCreature;
    Vec3 center;
    double radius = 0.0;
    double damage = 0.0;
    int roundsLeft = 0;
    DamageType type = DamageType::Plain;
};

struct SanctuaryArea
{
    int ownerId = kNoCreature;
    int team = kNoTeam;
    Vec3 center;
    double radius = 0.0;
    double reduction = 0.0;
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
    std::vector<SanctuaryArea> sanctuaries;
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

// After a win, everyone gets back up and unused healing is spent, so nobody has to stall the last enemy.
DELVECORE_API void EndCombat(CombatState& state, CombatEvents& events);

DELVECORE_API bool IsAttack(ActionKind kind);

// The total value of one kind of passive, or 0 without it.
DELVECORE_API double PassiveValue(const Unit& unit, PassiveKind kind);

// Standing, and not hidden from that team.
DELVECORE_API bool IsTargetable(const Unit& target, int byTeam);

// Something this unit has summoned that still stands, or null.
DELVECORE_API const Unit* StandingSummon(const CombatState& state, int unitId);

// Damage of each hit, with hiding and other bonuses counted in.
DELVECORE_API double HitDamage(const Unit& attacker, const ActionSpec& action);

// The melee attack this unit would make if an enemy left its reach now, or null if it can't.
DELVECORE_API const ActionSpec* OpportunityAttack(const Unit& unit);

DELVECORE_API bool IsPhysical(DamageType type);

// What one hit would really do, now and over the following turns, after shields, armor and resistance.
DELVECORE_API double DamageAfterDefenses(const Unit& target, const ActionSpec& action, double damage);

DELVECORE_API bool IsBehind(const Unit& target, const Unit& attacker, const Vec3& attackerFeet);

// Everyone a melee action would reach when swung at a target, allies included.
DELVECORE_API std::vector<int> MeleeTargets(const CombatState& state, const Creature& attacker, const ActionSpec& action, int targetId);

// Whether a construct could be placed here.
DELVECORE_API bool IsStandingRoom(const CombatState& state, const Creature& body);

DELVECORE_API ShotSpec ShotFor(const CombatState& state, const Unit& shooter, const ActionSpec& action, int targetId);

// The deck slots this unit has used up, now and in earlier fights. Cards it drew but never played aren't among them.
DELVECORE_API std::vector<int> SpentCards(const Unit& unit);

// Where a charge at the target would end, or empty when the target can't be reached that way.
DELVECORE_API std::optional<Vec3> FindChargeSpot(const CombatState& state, const Unit& unit, const ActionSpec& action, const Unit& target);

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
