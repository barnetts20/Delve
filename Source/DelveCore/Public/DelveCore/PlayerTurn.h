#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Combat.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Everything a player's interface needs to ask before acting: what an action needs to be aimed at,
// why it isn't allowed, and what it would probably do.
namespace delve
{
enum class Targeting
{
    Self, // nothing to choose
    Enemy,
    Ally, // or the user
    DownedAlly,
    Point // a spot on the floor, or a direction
};

DELVECORE_API Targeting TargetingOf(const ActionSpec& action);

// Aims an action at a unit. Shots go for the middle of what is visible.
DELVECORE_API ActionTarget AimAt(const CombatState& state, int unitId, std::size_t actionIndex, int targetId);

// Why the unit can't use this action now, in plain words. Empty when it can.
DELVECORE_API std::string WhyNotUsable(const Unit& unit, std::size_t actionIndex);

// The same for one target. Includes everything WhyNotUsable checks.
DELVECORE_API std::string WhyNotTarget(const CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target);

struct ForecastOutcome
{
    int unitId = kNoCreature;
    double hurtChance = 0.0;    // of losing any health or shield
    double averageDamage = 0.0; // health and shield together, counting misses
    double averageHelp = 0.0;   // health and shield gained
    double downChance = 0.0;
};

// Plays an action many times on copies of the fight and keeps count.
// It has its own random numbers, so it neither changes nor gives away the real result.
class ActionForecast
{
public:
    DELVECORE_API ActionForecast(const CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target, std::uint64_t seed);

    // Add a few each frame, and the forecast gets steadier.
    DELVECORE_API void AddSamples(int count);

    // Only units something could happen to.
    DELVECORE_API std::vector<ForecastOutcome> Outcomes() const;

    int SampleCount() const { return samples; }

private:
    struct Tally
    {
        int unitId = kNoCreature;
        int hurt = 0;
        int downed = 0;
        double damage = 0.0;
        double help = 0.0;
    };

    CombatState before;
    int unitId = kNoCreature;
    std::size_t actionIndex = 0;
    ActionTarget target;
    RandomStream random;
    std::vector<Tally> tallies;
    int samples = 0;
};

// "heavyBlow" becomes "Heavy blow".
DELVECORE_API std::string DisplayName(std::string_view id);

// One or two short sentences with the numbers that matter.
DELVECORE_API std::string DescribeAction(const ActionSpec& action);

// Short labels such as "Hidden" or "Bleeding 4".
DELVECORE_API std::vector<std::string> StatusLabels(const CombatState& state, const Unit& unit);
}
