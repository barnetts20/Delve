#pragma once

#include "DelveCore/AimTuning.h"
#include "DelveCore/Api.h"
#include "DelveCore/Cards.h"
#include "DelveCore/Combat.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace delve
{
// Measures what a card is really worth: the AI plays it in many situations taken from the middle of real fights,
// and the difference it makes is compared with one action point of the same unit's basic actions.
class CardBench
{
public:
    DELVECORE_API CardBench(const UnitCatalog& units, const AimTuning& aim, int situations, std::uint64_t seed);

    // In points, like a card's budget: 10 is one basic action. The unit gets the highest level and stats, so every part is awake.
    // The AI can look for the card's best moment, so its worst situations don't count. Neither do those of the basic action.
    DELVECORE_API double Measure(const CardSpec& card, const std::string& unitId);

    // False for what this can't judge: walls, summons, hiding, marks and getting people back up.
    DELVECORE_API static bool CanMeasure(const CardSpec& card);

private:
    struct Subject
    {
        std::vector<CombatState> situations;
        int unitId = kNoCreature;
        double basicWorth = 1.0;
    };

    const Subject& SubjectFor(const std::string& unitId);
    double AverageWorth(const Subject& subject, const std::vector<ActionSpec>& actions, int actionPoints) const;

    const UnitCatalog& units;
    AimTuning aim;
    int situations = 0;
    std::uint64_t seed = 0;
    std::map<std::string, Subject> subjects;
};

// How well a fight is going for the party, in health. Effects that will only matter later count for a part of what they usually do.
DELVECORE_API double StandingOf(const CombatState& state);
}
