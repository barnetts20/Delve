#include "DelveCore/PlayerTurn.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>

namespace delve
{
namespace
{
// Up to one decimal, and none when it is a whole number.
std::string Number(double value)
{
    char text[32];
    const double rounded = std::round(value * 10.0) / 10.0;
    std::snprintf(text, sizeof(text), rounded == std::floor(rounded) ? "%.0f" : "%.1f", rounded);
    return text;
}

std::string Percent(double share) { return Number(std::round(share * 100.0)) + "%"; }

std::string Turns(int count) { return std::to_string(count) + (count == 1 ? " turn" : " turns"); }

const char* DamageWord(DamageType type)
{
    switch (type)
    {
    case DamageType::Slash: return "slashing ";
    case DamageType::Pierce: return "piercing ";
    case DamageType::Blunt: return "blunt ";
    case DamageType::Heat: return "heat ";
    case DamageType::Cold: return "cold ";
    case DamageType::Electric: return "electric ";
    case DamageType::Caustic: return "caustic ";
    case DamageType::Poison: return "poison ";
    case DamageType::Psychic: return "psychic ";
    case DamageType::Holy: return "holy ";
    default: return "";
    }
}

std::string WhyNotSelf(const CombatState& state, const Unit& unit, const ActionSpec& action)
{
    if (action.kind == ActionKind::Hide)
    {
        for (const Unit& other : state.units)
        {
            if (other.standing && other.team != unit.team && GapBetween(unit.body, other.body) < action.range)
            {
                return "An enemy is within " + Number(action.range) + " m";
            }
        }
        return "Too much in the open";
    }
    if (action.kind == ActionKind::Mind)
    {
        return "No enemy in sight";
    }
    return action.kind == ActionKind::Heal ? "Nobody in range is hurt" : "Can't be used now";
}

std::string WhyNotUnit(const CombatState& state, const Unit& unit, const ActionSpec& action, const Unit* target)
{
    const Targeting targeting = TargetingOf(action);
    if (target == nullptr)
    {
        return "Choose a target";
    }
    const bool isAlly = target->team == unit.team;
    if (targeting == Targeting::Enemy && isAlly)
    {
        return "Needs an enemy";
    }
    if (targeting != Targeting::Enemy && !isAlly)
    {
        return "Needs an ally";
    }
    if (targeting == Targeting::DownedAlly && target->standing)
    {
        return "Only for someone who is down";
    }
    if (targeting != Targeting::DownedAlly && !target->standing)
    {
        return "Already down";
    }
    if (!isAlly && !IsTargetable(*target, unit.team))
    {
        return "Hidden";
    }
    if (GapBetween(unit.body, target->body) > action.range + action.charge)
    {
        return "Out of range";
    }
    if (IsAttack(action.kind) && !IsTargetAllowed(state, unit, action, target->id))
    {
        return "Must attack its challenger";
    }
    switch (action.kind)
    {
    case ActionKind::Projectile:
    case ActionKind::Mind:
    case ActionKind::Shove:
    case ActionKind::Mark:
    case ActionKind::Analyze: return FindAimPoint(state.world, unit.id, target->id) ? "" : "Nothing of it is visible";
    case ActionKind::Melee:
        return CheckMeleeContact(state, unit.body, target->body) == MeleeContact::Blocked || action.charge > 0.0 ? "Something is in the way" : "";
    case ActionKind::Catalyze: return target->lingering.empty() ? "Nothing to catalyze" : "";
    case ActionKind::Heal: return target->health >= target->spec.health ? "Not hurt" : "";
    case ActionKind::HelpUp: return "Someone is standing in the way";
    default: return "";
    }
}

std::string WhyNotPoint(const Unit& unit, const ActionSpec& action, const Vec3& point)
{
    const double reach = action.range + (action.kind == ActionKind::Hazard ? action.radius : 0.0);
    if (action.kind == ActionKind::RaiseWall)
    {
        return "Someone is standing there";
    }
    return Length(point - unit.body.feet) > reach ? "Out of range" : "No room there";
}
}

Targeting TargetingOf(const ActionSpec& action)
{
    switch (action.kind)
    {
    case ActionKind::Mind: return action.everyoneSeen ? Targeting::Self : Targeting::Enemy;
    case ActionKind::Projectile:
    case ActionKind::Melee:
    case ActionKind::Shove:
    case ActionKind::Mark:
    case ActionKind::Catalyze:
    case ActionKind::Analyze: return Targeting::Enemy;
    case ActionKind::Shield:
    case ActionKind::Heal: return action.radius > 0.0 ? Targeting::Self : Targeting::Ally;
    case ActionKind::Empower: return Targeting::Ally;
    case ActionKind::HelpUp: return Targeting::DownedAlly;
    case ActionKind::Blast: return action.aroundUser ? Targeting::Self : Targeting::Point;
    case ActionKind::Suppress:
    case ActionKind::Hazard:
    case ActionKind::Summon:
    case ActionKind::RaiseWall: return Targeting::Point;
    case ActionKind::Challenge:
    case ActionKind::Rush:
    case ActionKind::Hide:
    case ActionKind::Sanctuary: return Targeting::Self;
    }
    return Targeting::Self;
}

ActionTarget AimAt(const CombatState& state, int unitId, std::size_t actionIndex, int targetId)
{
    const Unit* unit = FindUnit(state, unitId);
    const Unit* target = FindUnit(state, targetId);
    if (unit == nullptr || target == nullptr || actionIndex >= unit->spec.actions.size())
    {
        return {};
    }
    if (unit->spec.actions[actionIndex].kind == ActionKind::Projectile)
    {
        if (const std::optional<AimSolution> aim = FindAimPoint(state.world, unitId, targetId))
        {
            return {targetId, aim->point};
        }
    }
    return {targetId, target->body.feet};
}

std::string WhyNotUsable(const Unit& unit, std::size_t actionIndex)
{
    if (actionIndex >= unit.spec.actions.size())
    {
        return "No such action";
    }
    const ActionSpec& action = unit.spec.actions[actionIndex];
    if (!action.blocked.empty())
    {
        return action.blocked;
    }
    if (action.usesPerFight > 0 && unit.usesSpent[actionIndex] >= action.usesPerFight)
    {
        return action.deckSlot >= 0 ? "Already played" : "Used up for this fight";
    }
    if (unit.turnsTaken < unit.readyOnTurn[actionIndex])
    {
        return "Ready in " + Turns(unit.readyOnTurn[actionIndex] - unit.turnsTaken);
    }
    if (action.oncePerTurn &&
        std::find(unit.actionsUsed.begin(), unit.actionsUsed.end(), static_cast<int>(actionIndex)) != unit.actionsUsed.end())
    {
        return "Once per turn";
    }
    if (action.followsAttack && !unit.hasAttacked)
    {
        return "Attack first";
    }
    if (unit.actionPoints < action.cost)
    {
        return action.cost == 1 ? "Needs an action point" : "Needs " + std::to_string(action.cost) + " action points";
    }
    return "";
}

std::string WhyNotTarget(const CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target)
{
    const Unit* unit = FindUnit(state, unitId);
    if (unit == nullptr)
    {
        return "Choose a unit";
    }
    std::string reason = WhyNotUsable(*unit, actionIndex);
    if (!reason.empty())
    {
        return reason;
    }
    const ActionSpec& action = unit->spec.actions[actionIndex];
    const Targeting targeting = TargetingOf(action);
    const bool aimsAtUnit = targeting == Targeting::Enemy || targeting == Targeting::Ally || targeting == Targeting::DownedAlly;
    // The rules let a shot go anywhere, which isn't something to offer a player.
    if (action.kind == ActionKind::Projectile)
    {
        return WhyNotUnit(state, *unit, action, FindUnit(state, target.unitId));
    }
    // The rules themselves have the last word. The rest only explains it.
    CombatState trial = state;
    CombatEvents ignored;
    if (UseAction(trial, unitId, actionIndex, target, ignored))
    {
        return "";
    }
    reason = aimsAtUnit                    ? WhyNotUnit(state, *unit, action, FindUnit(state, target.unitId))
        : targeting == Targeting::Point ? WhyNotPoint(*unit, action, target.point)
                                        : WhyNotSelf(state, *unit, action);
    return reason.empty() ? "Can't be used there" : reason;
}

ActionForecast::ActionForecast(const CombatState& state, int forUnitId, std::size_t forAction, const ActionTarget& atTarget, std::uint64_t seed)
    : before(state)
    , unitId(forUnitId)
    , actionIndex(forAction)
    , target(atTarget)
    , random(seed, StreamId::Preview)
{
    for (const Unit& unit : before.units)
    {
        tallies.push_back({unit.id});
    }
}

void ActionForecast::AddSamples(int count)
{
    CombatEvents events;
    for (int i = 0; i < count; ++i)
    {
        CombatState trial = before;
        trial.random = random;
        events.clear();
        UseAction(trial, unitId, actionIndex, target, events);
        random = trial.random;
        ++samples;
        for (std::size_t u = 0; u < before.units.size(); ++u)
        {
            const Unit& old = before.units[u];
            const Unit& now = trial.units[u];
            if (!old.standing && !now.standing)
            {
                continue;
            }
            const double change = (now.standing ? now.health + now.shield : 0.0) - (old.standing ? old.health + old.shield : 0.0);
            tallies[u].hurt += change < -1e-9 ? 1 : 0;
            tallies[u].downed += old.standing && !now.standing ? 1 : 0;
            tallies[u].damage += std::max(0.0, -change);
            tallies[u].help += std::max(0.0, change);
        }
    }
}

std::vector<ForecastOutcome> ActionForecast::Outcomes() const
{
    std::vector<ForecastOutcome> outcomes;
    for (const Tally& tally : tallies)
    {
        if (samples > 0 && (tally.hurt > 0 || tally.help > 0.0))
        {
            const double n = samples;
            outcomes.push_back({tally.unitId, tally.hurt / n, tally.damage / n, tally.help / n, tally.downed / n});
        }
    }
    return outcomes;
}

std::string DisplayName(std::string_view id)
{
    std::string name;
    for (const char c : id)
    {
        const unsigned char letter = static_cast<unsigned char>(c);
        if (name.empty())
        {
            name += static_cast<char>(std::toupper(letter));
        }
        else if (std::isupper(letter) != 0)
        {
            name += ' ';
            name += static_cast<char>(std::tolower(letter));
        }
        else
        {
            name += c;
        }
    }
    return name;
}

std::string DescribeAction(const ActionSpec& action)
{
    const std::string within = " within " + Number(action.range) + " m";
    const std::string around = " within " + Number(action.radius) + " m";
    const std::string damage = Number(action.damage) + " " + DamageWord(action.damageType) + "damage";
    std::string text;
    switch (action.kind)
    {
    case ActionKind::Projectile:
        text = (action.count > 1 ? std::to_string(action.count) + " shots of " : "") + damage + ", up to " + Number(action.range) + " m.";
        break;
    case ActionKind::Melee:
        text = damage + (action.arcDegrees > 0.0 ? " to everyone in a " + Number(action.arcDegrees) + " degree arc" : "") + ", reach " +
            Number(action.range) + " m.";
        break;
    case ActionKind::Mind:
        text = damage + (action.everyoneSeen ? " to every enemy you can see" : " to an enemy you can see") + within + ". Never misses." +
            (action.turnsTarget ? " Then it attacks the nearest creature on its own side, if it can." : "");
        break;
    case ActionKind::Blast:
        text = damage + " to everyone" + around + (action.aroundUser ? " of you, but not you." : " of a point, up to " + Number(action.range) + " m away.");
        break;
    case ActionKind::Shove: text = damage + " to an enemy" + within + "."; break;
    case ActionKind::Hazard:
        text = "An area " + Number(action.radius * 2.0) + " m wide that does " + damage + " to anyone who walks in or starts a turn there, for " +
            std::to_string(action.rounds) + " rounds.";
        break;
    case ActionKind::Shield:
        text = (action.radius > 0.0 ? "Every ally" + around : "An ally" + within) + " absorbs the next " + Number(action.amount) + " damage.";
        break;
    case ActionKind::Heal:
        text = (action.radius > 0.0 ? "Every ally" + around : "An ally" + within) + " regains " + Number(action.amount) + " health." +
            (action.repeats > 0 ? " Happens again at the start of your next " + Turns(action.repeats) + ", unless you lose health." : "");
        break;
    case ActionKind::Mark: text = "Allies aim twice as well at one enemy" + within +
        (action.exposeScale > 1.0 ? ", and it takes " + Percent(action.exposeScale - 1.0) + " more damage" : "") + ".";
        break;
    case ActionKind::RaiseWall: text = "A barrier " + Number(action.radius * 2.0) + " m wide that only stops enemy shots, until your next turn."; break;
    case ActionKind::HelpUp: text = "Gets a fallen ally" + within + " back up with " + Percent(action.amount) + " health."; break;
    case ActionKind::Challenge: text = "Every enemy" + around + " must attack you if it can, until your next turn." +
        (action.amount > 0.0 ? " You absorb the next " + Number(action.amount) + " damage." : "");
        break;
    case ActionKind::Empower: text = "The next attack of an ally" + within + " does " + Number(action.amount) + " more damage."; break;
    case ActionKind::Rush: text = Number(action.amount) + " m more movement, and " + Number(action.damage) + " more damage on your next attack."; break;
    case ActionKind::Hide:
        text = "Can't be targeted until you attack. The next attack does " + Number(action.amount) + " times the damage. Needs no enemy" + within +
            (action.needsCover ? ", and cover" : "") + ". Ends your movement.";
        break;
    case ActionKind::Suppress:
        text = "Enemies" + around + " of a point aim " + Percent(action.aimPenalty - 1.0) + " worse" +
            (action.drawsFire ? " and must attack you if they can" : "") + ", until your next turn.";
        break;
    case ActionKind::Sanctuary: text = "Allies" + around + " of here take " + Number(action.amount) + " less damage from each hit, until your next turn."; break;
    case ActionKind::Catalyze: text = "All damage over time on an enemy" + within + " strikes" +
            (action.amount > 1.0 ? " with " + Number(action.amount) + " times its strength" : std::string(" once more")) + ", right away.";
        break;
    case ActionKind::Summon: text = "Places a " + DisplayName(action.summons) + within + "."; break;
    case ActionKind::Analyze: text = "The party's next attack on one enemy" + within + " does " + Percent(action.amount) + " more damage."; break;
    }
    if (action.charge > 0.0)
    {
        text += " First runs up to " + Number(action.charge) + " m to the target.";
    }
    if (action.shattersSummon)
    {
        text += " If your double is standing, it shatters with a blast of its own.";
    }
    if (action.extraDamage > 0.0)
    {
        text += " Each hit that hurts does another " + Number(action.extraDamage) + " " + DamageWord(action.extraType) + "damage.";
    }
    if (action.pierces > 0)
    {
        text += " Goes through " + std::to_string(action.pierces) + (action.pierces == 1 ? " body." : " bodies.");
    }
    if (action.ignoresArmor)
    {
        text += " Ignores armor.";
    }
    if (action.dazes > 0)
    {
        text += " The target loses " + std::to_string(action.dazes) + " action point" + (action.dazes == 1 ? "" : "s") + " next turn.";
    }
    if (action.moveScale < 1.0 && action.kind != ActionKind::Suppress)
    {
        text += " Slows by " + Percent(1.0 - action.moveScale) + ".";
    }
    if (action.alsoEmpowers > 0.0)
    {
        text += " Its next attack does " + Number(action.alsoEmpowers) + " more damage.";
    }
    if (action.push < 0.0)
    {
        text += " Pulls everyone " + Number(-action.push) + " m toward the middle.";
    }
    if (action.push > 0.0)
    {
        text += " Pushes " + Number(action.push) + " m.";
    }
    if (action.fragments > 0)
    {
        text += " Throws " + std::to_string(action.fragments) + " fragments up to " + Number(kFragmentRange) + " m out, each doing " +
            Number(action.damage * action.fragmentShare) + " to the first thing it hits, friend or foe.";
    }
    if (action.splashShare > 0.0)
    {
        text += " Everyone within " + Number(action.splashRadius) + " m of the target takes " + Percent(action.splashShare) + " of it.";
    }
    if (action.weakenShare > 0.0)
    {
        text += " Whoever it hurts does " + Percent(action.weakenShare) + " less damage until your next turn.";
    }
    if (action.aimPenalty > 1.0 && action.kind != ActionKind::Suppress)
    {
        text += " Whoever it hurts aims " + Percent(action.aimPenalty - 1.0) + " worse.";
    }
    if (action.healSelfShare > 0.0)
    {
        text += " Heals you for " + Percent(action.healSelfShare) + " of the damage.";
    }
    if (action.healAllyShare > 0.0)
    {
        text += " Heals a wounded friend for " + Percent(action.healAllyShare) + " of the damage.";
    }
    if (action.behindScale > 1.0)
    {
        text += " " + Number(action.behindScale) + " times the damage from behind.";
    }
    if (action.lingerShare > 0.0)
    {
        text += " Another " + Percent(action.lingerShare) + " over " + Turns(action.lingerTurns) + ".";
    }
    if (action.usesPerFight > 0 && action.tag != "card")
    {
        text += " " + std::to_string(action.usesPerFight) + " times per fight.";
    }
    if (action.cooldown > 0)
    {
        text += " Recharges in " + Turns(action.cooldown) + ".";
    }
    return text;
}

std::vector<std::string> StatusLabels(const CombatState& state, const Unit& unit)
{
    std::vector<std::string> labels;
    const auto addIf = [&labels](bool applies, const std::string& label)
    {
        if (applies)
        {
            labels.push_back(label);
        }
    };
    double burning = 0.0;
    double bleeding = 0.0;
    double poisoned = 0.0;
    double other = 0.0;
    for (const LingeringDamage& effect : unit.lingering)
    {
        (effect.type == DamageType::Heat ? burning : effect.type == DamageType::Poison ? poisoned : IsPhysical(effect.type) ? bleeding : other) +=
            effect.damage;
    }
    addIf(unit.hidden, "Hidden");
    addIf(burning > 0.0, "Burning " + Number(burning));
    addIf(bleeding > 0.0, "Bleeding " + Number(bleeding));
    addIf(poisoned > 0.0, "Poisoned " + Number(poisoned));
    addIf(other > 0.0, "Suffering " + Number(other));
    const Unit* challenger = FindUnit(state, unit.challengedBy);
    addIf(challenger != nullptr, "Challenged by " + (challenger != nullptr ? DisplayName(challenger->spec.id) : std::string()));
    addIf(unit.markedBy != kNoCreature, "Marked");
    addIf(unit.analyzed > 0.0, "Analyzed +" + Percent(unit.analyzed));
    addIf(unit.aimPenalty > 1.0, "Aims worse");
    addIf(unit.moveScale < 1.0, "Slowed");
    addIf(unit.chill > 0, "Chilled " + std::to_string(unit.chill));
    addIf(unit.dazed > 0, "Dazed");
    addIf(unit.weakened > 0.0, "Weakened " + Percent(unit.weakened));
    addIf(unit.armorLost > 0.0, "Armor -" + Number(unit.armorLost));
    addIf(unit.maintainedTurns > 0, "Keeps healing for " + Turns(unit.maintainedTurns));
    addIf(unit.bonusDamage > 0.0, "Next attack +" + Number(unit.bonusDamage));
    return labels;
}
}
