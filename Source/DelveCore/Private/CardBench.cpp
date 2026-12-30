#include "DelveCore/CardBench.h"

#include "DelveCore/CombatAi.h"
#include "DelveCore/DelveRun.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace delve
{
namespace
{
constexpr double kBestShare = 0.6; // of the situations
constexpr double kFallen = 6.0;    // on top of the health it lost: it will do nothing more
constexpr double kSturdier = 4.0;
constexpr double kWoundedShare = 0.5; // of health, for judging healing: nobody plays it on a healthy party
constexpr double kWoundsCarry = 1.4; // the party's health has to last until the next restoration

double WorthOfHinder(const Unit& unit)
{
    return (1.0 - 1.0 / std::max(1.0, unit.aimPenalty)) * 6.0 + (1.0 - unit.moveScale) * 3.0 + unit.weakened * 14.0 + unit.dazed * 5.0 +
        (unit.exposedScale - 1.0) * 28.0 + unit.analyzed * 12.0 + (unit.markedBy != kNoCreature ? 4.0 : 0.0) + unit.armorLost * 2.0;
}

double LingeringTotal(const Unit& unit)
{
    double total = 0.0;
    for (const LingeringDamage& effect : unit.lingering)
    {
        total += effect.damage * effect.turnsLeft;
    }
    return std::min(total * 0.85, unit.health); // some of it comes too late
}
}

double StandingOf(const CombatState& state)
{
    double standing = 0.0;
    for (const Unit& unit : state.units)
    {
        const double side = unit.team == kPartyTeam ? 1.0 : -1.0;
        if (unit.spec.isConstruct)
        {
            standing += unit.standing ? side * (6.0 + unit.health * 0.4) : 0.0;
            continue;
        }
        if (!unit.standing)
        {
            standing -= side * kFallen;
            continue;
        }
        const double carry = unit.team == kPartyTeam ? kWoundsCarry : 1.0;
        standing += side * (unit.health - LingeringTotal(unit)) * carry + side * std::min(unit.shield, unit.spec.health * 0.5) * 0.75;
        standing += side * (unit.bonusDamage * 0.7 + (unit.hidden ? 8.0 : 0.0)) - side * WorthOfHinder(unit);
        standing += unit.challengedBy != kNoCreature ? -side * 3.0 : 0.0;
        if (unit.maintainedTurns > 0)
        {
            // It may be interrupted, and allies move apart.
            const ActionSpec& heal = unit.spec.actions[static_cast<std::size_t>(unit.maintained)];
            for (const Unit& ally : state.units)
            {
                const bool reached = ally.team == unit.team && ally.standing && !ally.spec.isConstruct && GapBetween(ally.body, unit.body) <= heal.radius;
                standing += reached ? side * std::min(heal.amount * unit.maintainedTurns, ally.spec.health - ally.health) * 0.65 * carry : 0.0;
            }
        }
        for (const HazardArea& hazard : state.hazards)
        {
            const bool inside = std::hypot(unit.body.feet.x - hazard.center.x, unit.body.feet.y - hazard.center.y) <= hazard.radius + unit.body.radius;
            standing -= inside ? side * hazard.damage * (0.6 + 0.4 * std::min(hazard.roundsLeft, 3)) : 0.0;
        }
        for (const SanctuaryArea& area : state.sanctuaries)
        {
            const bool inside = std::hypot(unit.body.feet.x - area.center.x, unit.body.feet.y - area.center.y) <= area.radius;
            standing += inside && area.team == unit.team ? side * area.reduction * 1.5 : 0.0;
        }
    }
    return standing;
}

CardBench::CardBench(const UnitCatalog& inUnits, const AimTuning& inAim, int inSituations, std::uint64_t inSeed)
    : units(inUnits)
    , aim(inAim)
    , situations(inSituations)
    , seed(inSeed)
{
}

const CardBench::Subject& CardBench::SubjectFor(const std::string& unitId)
{
    const auto known = subjects.find(unitId);
    if (known != subjects.end())
    {
        return known->second;
    }
    Subject subject;
    subject.unitId = 1;
    const UnitSpec* unit = units.Find(unitId);
    std::vector<UnitSpec> party{*unit};
    for (const char* other : {"defender", "specialist", "elementalist", "doctor"})
    {
        if (party.size() < 4 && unitId != other)
        {
            party.push_back(*units.Find(other));
        }
    }
    RandomStream random(seed, StreamId::Loot);
    for (int attempt = 0; static_cast<int>(subject.situations.size()) < situations && attempt < situations * 4; ++attempt)
    {
        const EnemyGroup& group = units.enemyGroups[static_cast<std::size_t>(attempt) % units.enemyGroups.size()];
        std::vector<UnitSpec> enemies;
        for (const std::string& enemy : group.units)
        {
            enemies.push_back(*units.Find(enemy));
        }
        const std::uint64_t fightSeed = seed * 1000 + static_cast<std::uint64_t>(attempt);
        CombatState state = StartCombat(BuildRandomArena(fightSeed), party, enemies, aim, fightSeed);
        RandomStream preview(fightSeed, StreamId::Preview);
        const int stopAfter = static_cast<int>(random.NextUnit() * 4.0); // of the unit's own turns
        CombatEvents ignored;
        int own = 0;
        while (WinningTeam(state) == kNoTeam)
        {
            const int active = StartNextTurn(state, ignored);
            if (active == subject.unitId && own++ >= stopAfter)
            {
                // Sturdy enemies, so a strong card isn't wasted on one that is almost down. Deeper floors have those anyway.
                for (Unit& enemy : state.units)
                {
                    if (enemy.team != kPartyTeam)
                    {
                        enemy.health += enemy.spec.health * (kSturdier - 1.0);
                        enemy.spec.health *= kSturdier;
                    }
                }
                subject.situations.push_back(state);
                break;
            }
            TakeAiTurn(state, active, preview, ignored);
            ignored.clear();
        }
    }
    subject.basicWorth = 1.0;
    std::vector<ActionSpec> basics;
    for (const ActionSpec& action : unit->actions)
    {
        if (IsAttack(action.kind) && action.cost > 0 && !action.oncePerTurn && action.cooldown == 0)
        {
            basics.push_back(action);
        }
    }
    // Some weapons need two points for one attack.
    subject.basicWorth = std::max({1.0, AverageWorth(subject, basics, 1), AverageWorth(subject, basics, 2) / 2.0});
    return subjects.emplace(unitId, std::move(subject)).first->second;
}

double CardBench::AverageWorth(const Subject& subject, const std::vector<ActionSpec>& actions, int actionPoints) const
{
    std::vector<double> worths;
    for (std::size_t i = 0; i < subject.situations.size(); ++i)
    {
        CombatState state = subject.situations[i];
        Unit& unit = *FindUnit(state, subject.unitId);
        unit.spec.actions = actions;
        unit.usesSpent.assign(actions.size(), 0);
        unit.readyOnTurn.assign(actions.size(), 0);
        unit.actionPoints = actionPoints;
        for (Unit& other : state.units)
        {
            other.maintainedTurns = 0;
        }
        if (actions.size() == 1 && actions.front().kind == ActionKind::Heal)
        {
            for (Unit& ally : state.units)
            {
                ally.health = ally.team == unit.team ? std::min(ally.health, ally.spec.health * kWoundedShare) : ally.health;
            }
        }
        const double before = StandingOf(state);
        RandomStream preview(seed + i, StreamId::Preview);
        CombatEvents ignored;
        TakeAiTurn(state, subject.unitId, preview, ignored);
        worths.push_back(StandingOf(state) - before);
    }
    std::sort(worths.begin(), worths.end(), std::greater<double>());
    const std::size_t counted = std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(worths.size()) * kBestShare));
    double total = 0.0;
    for (std::size_t i = 0; i < counted && i < worths.size(); ++i)
    {
        total += worths[i];
    }
    return total / static_cast<double>(counted);
}

bool CardBench::CanMeasure(const CardSpec& card)
{
    const ActionKind kind = card.action.kind;
    return card.usesWeapon || !(kind == ActionKind::RaiseWall || kind == ActionKind::Summon || kind == ActionKind::Hide || kind == ActionKind::Mark ||
        kind == ActionKind::HelpUp);
}

double CardBench::Measure(const CardSpec& card, const std::string& unitId)
{
    const Subject& subject = SubjectFor(unitId);
    UnitSpec master = *units.Find(unitId);
    master.level = 20;
    master.stats.fill(100.0);
    const double perception = master.perception;
    master.perception = 100.0; // only to wake the parts; the fight uses the real one
    ActionSpec action = MakeCardAction(card, master);
    master.perception = perception;
    action.deckSlot = -1; // or the AI would save it for later
    return AverageWorth(subject, {action}, action.cost) / subject.basicWorth * 10.0;
}
}
