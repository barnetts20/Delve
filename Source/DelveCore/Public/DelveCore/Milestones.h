#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Units.h"

#include <string>
#include <string_view>
#include <vector>

namespace delve
{
// One change a milestone makes. Exactly one of these shapes, depending on the kind.
struct MilestoneEffect
{
    enum class Kind
    {
        Stat,     // scales, then adds to, one of the unit's numbers
        Action,   // the same for a number on every action the target matches
        Reaction, // the same for a reaction
        Summon,   // the same for the constructs the unit places
        Grant,    // a new action
        Copy,     // a second version of an action, with its own cost
        Passive
    };
    Kind kind = Kind::Stat;
    std::string target;       // an action's id or tag, or a reaction's id
    std::string whenHolding;  // only with a main weapon of this type
    std::string field;
    double scale = 1.0;
    double add = 0.0;
    ActionSpec action; // for Grant and Copy
    PassiveSpec passive;
};

struct MilestoneSpec
{
    std::string id;
    std::string name;
    std::string pool; // a class or subclass
    int level = 1;
    std::string needs;       // another milestone's id
    std::string description;
    bool improvesCards = false; // has no effect until there are cards
    std::vector<MilestoneEffect> effects;
};

DELVECORE_API bool LoadMilestones(std::string_view json, std::string_view source, const UnitCatalog& catalog,
    std::vector<MilestoneSpec>& out, std::string& error);

// Returns false when there was nothing to change, for example without the weapon it is for.
DELVECORE_API bool ApplyMilestone(UnitSpec& unit, const MilestoneSpec& milestone);
}
