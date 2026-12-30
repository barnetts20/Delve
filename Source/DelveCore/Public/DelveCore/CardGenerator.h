#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Cards.h"
#include "DelveCore/RandomStream.h"

#include <string>
#include <string_view>
#include <vector>

// Builds new cards: a plain action, then modifiers one at a time until the budget is used up.
// A point is a tenth of what a basic attack does with one action point.
namespace delve
{
inline constexpr double kLeastFound = 35.0; // power of the weakest card to find after a fight
inline constexpr double kMostPower = 90.0;

// A number that depends on how strong something rolled, from 0 to 1.
struct RolledNumber
{
    double from = 0.0;
    double to = 0.0;

    double At(double roll) const { return from + (to - from) * roll; }
};

// What a card starts as, such as a shot, a strike or a spell.
struct CardBase
{
    std::string id;
    std::vector<std::string> nouns;
    double weight = 1.0;
    std::vector<int> costs;
    std::vector<Requirement> needs;
    double bonus = 0.0;     // extra budget, for a narrow requirement
    double mostPower = 90.0; // for actions that few modifiers suit
    bool usesWeapon = false;
    ActionSpec action;       // for a weapon, only its kind matters
    std::string coreField;   // what the core points buy
    double corePerPoint = 0.0;
    double coreStart = 0.0;
};

struct ModifierChange
{
    enum class Mode
    {
        Scale,
        Add,
        Set,
        Type,
        OneShot,
        Explosive
    };
    Mode mode = Mode::Add;
    std::string field;
    RolledNumber value;
    DamageType type = DamageType::Plain;
};

struct CardModifier
{
    std::string id;
    std::string word;  // in front of the noun, such as "burning"
    std::string after; // behind it, such as "of embers"
    std::string text;  // {0} is the first change's number; {0%}, {0+%} and {0-%} show it as a share, a gain or a loss
    std::vector<ActionKind> suits;
    std::string onlyBase;  // for a modifier made for one base
    std::string group;     // a card never has two from the same group
    double weight = 1.0;
    std::vector<Requirement> needs;
    bool canNeedStat = false;
    Stat stat = Stat::Strength;
    std::vector<ModifierChange> changes;
    RolledNumber flat;      // points it costs, whatever the core is
    RolledNumber core;      // and per point of the core
    bool perTarget = false; // it works on everyone the card reaches, so it costs more on a card that reaches more
    RolledNumber reach;     // how many more targets it adds, for one that makes the card wider
    bool isDrawback = false;
    int steps = 0; // for whole numbers: how many different strengths there are
};

struct CardRules
{
    std::vector<CardBase> bases;
    std::vector<CardModifier> modifiers;
};

struct CardOrder
{
    double power = kLeastFound;              // kStarterPower is a starter card, kMostPower the strongest there is
    std::string base;                        // empty for any
    const std::vector<UnitSpec>* party = nullptr; // when set, the card suits at least one of them
};

// How the budget was spent, for checking and for tuning.
struct CardReceipt
{
    struct Line
    {
        std::string modifier; // empty for the core
        double points = 0.0;
        int wakesAt = 1;
    };
    std::string base;
    double budget = 0.0;
    std::vector<Line> lines;
};

DELVECORE_API bool LoadCardRules(std::string_view json, std::string_view source, const UnitCatalog& units, CardRules& out, std::string& error);

// How many modifiers can be awake at a level, and the most power that gives.
DELVECORE_API int AwakeModifiers(int level);
DELVECORE_API double AwakePower(int level);

DELVECORE_API CardSpec GenerateCard(const CardRules& rules, const UnitCatalog& units, const CardOrder& order, RandomStream& random,
    CardReceipt* receipt = nullptr);

// Every rule a generated card breaks, in plain words. Empty when it is fine.
DELVECORE_API std::vector<std::string> CheckCard(const CardSpec& card, const CardReceipt& receipt, const UnitCatalog& units);

// How powerful a find can be after this many won fights. Deeper finds are better, but never all of them.
DELVECORE_API double RollPower(int fightsWon, RandomStream& random);
}
