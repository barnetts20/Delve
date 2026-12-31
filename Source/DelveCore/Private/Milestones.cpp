#include "DelveCore/Milestones.h"

#include "SpecReader.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>

namespace delve
{
namespace
{
bool Change(double& number, double scale, double add)
{
    number = number * scale + add;
    return true;
}

bool Change(int& number, double scale, double add)
{
    number = std::max(0, static_cast<int>(std::lround(number * scale + add)));
    return true;
}

bool Change(bool& flag, double, double add)
{
    flag = add > 0.0;
    return true;
}
}

bool ChangeAction(ActionSpec& action, std::string_view field, double scale, double add)
{
    if (field == "damage")
    {
        return Change(action.damage, scale, add);
    }
    if (field == "range")
    {
        return Change(action.range, scale, add);
    }
    if (field == "coneScale")
    {
        return Change(action.coneScale, scale, add);
    }
    if (field == "push")
    {
        return Change(action.push, scale, add);
    }
    if (field == "amount")
    {
        return Change(action.amount, scale, add);
    }
    if (field == "radius")
    {
        return Change(action.radius, scale, add);
    }
    if (field == "arcDegrees")
    {
        return Change(action.arcDegrees, scale, add);
    }
    if (field == "behindScale")
    {
        return Change(action.behindScale, scale, add);
    }
    if (field == "weakenShare")
    {
        return Change(action.weakenShare, scale, add);
    }
    if (field == "lingerShare")
    {
        return Change(action.lingerShare, scale, add);
    }
    if (field == "absorbedShare")
    {
        return Change(action.absorbedShare, scale, add);
    }
    if (field == "streakShare")
    {
        return Change(action.streakShare, scale, add);
    }
    if (field == "aimPenalty")
    {
        return Change(action.aimPenalty, scale, add);
    }
    if (field == "moveScale")
    {
        return Change(action.moveScale, scale, add);
    }
    if (field == "exposeScale")
    {
        return Change(action.exposeScale, scale, add);
    }
    if (field == "splashShare")
    {
        return Change(action.splashShare, scale, add);
    }
    if (field == "fragments")
    {
        return Change(action.fragments, scale, add);
    }
    if (field == "fragmentShare")
    {
        return Change(action.fragmentShare, scale, add);
    }
    if (field == "splashRadius")
    {
        return Change(action.splashRadius, scale, add);
    }
    if (field == "healAllyShare")
    {
        return Change(action.healAllyShare, scale, add);
    }
    if (field == "healSelfShare")
    {
        return Change(action.healSelfShare, scale, add);
    }
    if (field == "alsoEmpowers")
    {
        return Change(action.alsoEmpowers, scale, add);
    }
    if (field == "cost")
    {
        return Change(action.cost, scale, add);
    }
    if (field == "count")
    {
        return Change(action.count, scale, add);
    }
    if (field == "rounds")
    {
        return Change(action.rounds, scale, add);
    }
    if (field == "lingerTurns")
    {
        return Change(action.lingerTurns, scale, add);
    }
    if (field == "cooldown")
    {
        return Change(action.cooldown, scale, add);
    }
    if (field == "usesPerFight")
    {
        return Change(action.usesPerFight, scale, add);
    }
    if (field == "dazes")
    {
        return Change(action.dazes, scale, add);
    }
    if (field == "pierces")
    {
        return Change(action.pierces, scale, add);
    }
    if (field == "ignoresArmor")
    {
        return Change(action.ignoresArmor, scale, add);
    }
    if (field == "needsCover")
    {
        return Change(action.needsCover, scale, add);
    }
    if (field == "oncePerTurn")
    {
        return Change(action.oncePerTurn, scale, add);
    }
    if (field == "charge")
    {
        return Change(action.charge, scale, add);
    }
    if (field == "extraDamage")
    {
        return Change(action.extraDamage, scale, add);
    }
    if (field == "repeats")
    {
        return Change(action.repeats, scale, add);
    }
    return false;
}

namespace
{
bool ChangeUnit(UnitSpec& unit, const MilestoneEffect& effect)
{
    if (effect.field == "health")
    {
        return Change(unit.health, effect.scale, effect.add);
    }
    if (effect.field == "moveMeters")
    {
        return Change(unit.moveMeters, effect.scale, effect.add);
    }
    if (effect.field == "perception")
    {
        return Change(unit.perception, effect.scale, effect.add);
    }
    if (effect.field == "armor")
    {
        return Change(unit.armor, effect.scale, effect.add);
    }
    if (effect.field == "carriedShieldHealth")
    {
        return Change(unit.carriedShieldHealth, effect.scale, effect.add);
    }
    if (effect.field == "actionPoints")
    {
        return Change(unit.actionPoints, effect.scale, effect.add);
    }
    return false;
}

bool Matches(const ActionSpec& action, const std::string& target)
{
    return action.id == target || action.tag == target;
}

bool IsHolding(const UnitSpec& unit, const std::string& type)
{
    return std::any_of(unit.equipment.begin(), unit.equipment.end(),
        [&type](const ItemSpec& item) { return item.proficiency == type; });
}

bool ReadEffect(const JsonValue& value, std::string_view source, const UnitCatalog& catalog, MilestoneEffect& out, std::string& error)
{
    using Kind = MilestoneEffect::Kind;
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Choice<Kind>("kind", out.kind,
        {{"stat", Kind::Stat}, {"action", Kind::Action}, {"reaction", Kind::Reaction}, {"summon", Kind::Summon}, {"grant", Kind::Grant},
            {"copy", Kind::Copy}, {"passive", Kind::Passive}});
    if (value.Find("whenHolding") != nullptr)
    {
        reader.Text("whenHolding", out.whenHolding);
    }
    if (out.kind == Kind::Action || out.kind == Kind::Reaction || out.kind == Kind::Summon || out.kind == Kind::Copy)
    {
        reader.Text("target", out.target);
    }
    if (out.kind == Kind::Grant)
    {
        const JsonValue* action = reader.Required("action", JsonValue::Type::Object, "an object");
        if (action == nullptr || !ReadAction(*action, source, out.action, error))
        {
            return false;
        }
        if (const UnitSpec* summon = out.action.summons.empty() ? nullptr : catalog.Find(out.action.summons))
        {
            out.action.summonSpec = std::make_shared<const UnitSpec>(*summon);
        }
        return reader.Finish();
    }
    if (out.kind == Kind::Copy)
    {
        reader.Text("id", out.action.id);
        reader.Whole("cost", out.action.cost, 0, 3, true);
        out.action.oncePerTurn = true;
        return reader.Finish();
    }
    if (out.kind == Kind::Passive)
    {
        reader.Choice<PassiveKind>("passive", out.passive.kind,
            {{"killStack", PassiveKind::KillStack},
                {"killPoint", PassiveKind::KillPoint},
                {"killEmpower", PassiveKind::KillEmpower},
                {"killHeal", PassiveKind::KillHeal},
                {"killChain", PassiveKind::KillChain},
                {"pain", PassiveKind::Pain},
                {"surviveOnce", PassiveKind::SurviveOnce},
                {"secondWind", PassiveKind::SecondWind},
                {"riposte", PassiveKind::Riposte},
                {"extraReaction", PassiveKind::ExtraReaction},
                {"ambushBleed", PassiveKind::AmbushBleed},
                {"bleedBonus", PassiveKind::BleedBonus},
                {"stayHidden", PassiveKind::StayHidden},
                {"execute", PassiveKind::Execute},
                {"stopMovement", PassiveKind::StopMovement},
                {"interpose", PassiveKind::Interpose},
                {"weakenChallenged", PassiveKind::WeakenChallenged},
                {"longChallenge", PassiveKind::LongChallenge},
                {"shieldReturns", PassiveKind::ShieldReturns},
                {"overwatch", PassiveKind::Overwatch},
                {"lingerSpread", PassiveKind::LingerSpread},
                {"lingerVulnerable", PassiveKind::LingerVulnerable},
                {"reflect", PassiveKind::Reflect},
                {"startShield", PassiveKind::StartShield},
                {"shieldRegen", PassiveKind::ShieldRegen},
                {"startShieldAllies", PassiveKind::StartShieldAllies},
                {"startPoint", PassiveKind::StartPoint},
                {"overheal", PassiveKind::Overheal},
                {"deathBlast", PassiveKind::DeathBlast},
                {"domino", PassiveKind::Domino},
                {"flankWide", PassiveKind::FlankWide},
                {"knockDown", PassiveKind::KnockDown},
                {"overchannel", PassiveKind::Overchannel}});
        reader.Number("value", out.passive.value, 0.0, 1000.0, true);
        return reader.Finish();
    }
    reader.Text("field", out.field);
    reader.Number("scale", out.scale, 0.0, 100.0, false);
    reader.Number("add", out.add, -1000.0, 1000.0, false);
    UnitSpec anyUnit;
    ActionSpec anyAction;
    const bool isKnown = out.kind == Kind::Action ? ChangeAction(anyAction, out.field, out.scale, out.add)
        : out.kind == Kind::Reaction              ? out.field == "reduction" || out.field == "range"
        : out.kind == Kind::Summon                ? ChangeUnit(anyUnit, out) || ChangeAction(anyAction, out.field, out.scale, out.add)
                                                  : ChangeUnit(anyUnit, out);
    if (reader.Ok() && !isKnown)
    {
        return reader.Fail(value.line, "nothing called \"" + out.field + "\" to change");
    }
    return reader.Finish();
}
}

bool LoadMilestones(std::string_view json, std::string_view source, const UnitCatalog& catalog, std::vector<MilestoneSpec>& out,
    std::string& error)
{
    JsonValue root;
    if (!ParseJson(json, source, root, error))
    {
        return false;
    }
    std::vector<MilestoneSpec> loaded;
    ObjectReader reader(root, source, error);
    if (const JsonValue* list = reader.Required("milestones", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& entry : list->items)
        {
            MilestoneSpec milestone;
            ObjectReader inner(entry, source, error);
            if (!inner.Ok())
            {
                return false;
            }
            inner.Text("id", milestone.id);
            inner.Text("name", milestone.name);
            inner.Text("pool", milestone.pool);
            inner.Text("description", milestone.description);
            inner.Whole("level", milestone.level, 1, 20, true);
            inner.Flag("improvesCards", milestone.improvesCards);
            const auto earlier = [&loaded](const std::string& id)
            { return std::any_of(loaded.begin(), loaded.end(), [&id](const MilestoneSpec& other) { return other.id == id; }); };
            if (entry.Find("needs") != nullptr)
            {
                inner.Text("needs", milestone.needs);
                if (inner.Ok() && !earlier(milestone.needs))
                {
                    return inner.Fail(entry.line, "\"" + milestone.id + "\" needs \"" + milestone.needs + "\", which must come before it");
                }
            }
            if (inner.Ok() && catalog.FindClass(milestone.pool) == nullptr && catalog.Find(milestone.pool) == nullptr)
            {
                return inner.Fail(entry.line, "unknown pool \"" + milestone.pool + "\"");
            }
            if (inner.Ok() && earlier(milestone.id))
            {
                return inner.Fail(entry.line, "milestone \"" + milestone.id + "\" appears twice");
            }
            if (const JsonValue* effects = inner.Optional("effects", JsonValue::Type::Array, "a list"))
            {
                for (const JsonValue& effect : effects->items)
                {
                    if (!ReadEffect(effect, source, catalog, milestone.effects.emplace_back(), error))
                    {
                        return false;
                    }
                }
            }
            if (!inner.Finish())
            {
                return false;
            }
            loaded.push_back(std::move(milestone));
        }
    }
    if (!reader.Finish())
    {
        return false;
    }
    out = std::move(loaded);
    return true;
}

bool ApplyMilestone(UnitSpec& unit, const MilestoneSpec& milestone)
{
    using Kind = MilestoneEffect::Kind;
    bool anyFound = milestone.effects.empty();
    for (const MilestoneEffect& effect : milestone.effects)
    {
        if (!effect.whenHolding.empty() && !IsHolding(unit, effect.whenHolding))
        {
            continue;
        }
        bool found = false;
        switch (effect.kind)
        {
        case Kind::Stat: found = ChangeUnit(unit, effect); break;
        case Kind::Action:
            for (ActionSpec& action : unit.actions)
            {
                found = (Matches(action, effect.target) && ChangeAction(action, effect.field, effect.scale, effect.add)) || found;
            }
            break;
        case Kind::Reaction:
            for (ReactionSpec& reaction : unit.reactions)
            {
                if (reaction.id == effect.target)
                {
                    found = Change(effect.field == "range" ? reaction.range : reaction.reduction, effect.scale, effect.add);
                }
            }
            break;
        case Kind::Summon:
            for (ActionSpec& action : unit.actions)
            {
                if (Matches(action, effect.target) && action.summonSpec != nullptr)
                {
                    UnitSpec construct = *action.summonSpec;
                    found = ChangeUnit(construct, effect);
                    for (ActionSpec& own : construct.actions)
                    {
                        found = (!found && ChangeAction(own, effect.field, effect.scale, effect.add)) || found;
                    }
                    action.summonSpec = std::make_shared<const UnitSpec>(std::move(construct));
                }
            }
            break;
        case Kind::Grant:
            unit.actions.push_back(effect.action);
            found = true;
            break;
        case Kind::Copy:
        {
            const auto original = std::find_if(unit.actions.begin(), unit.actions.end(),
                [&effect](const ActionSpec& action) { return Matches(action, effect.target); });
            if (original != unit.actions.end())
            {
                ActionSpec copy = *original;
                copy.id = effect.action.id;
                copy.cost = effect.action.cost;
                copy.oncePerTurn = true;
                unit.actions.push_back(std::move(copy));
                found = true;
            }
            break;
        }
        case Kind::Passive:
            unit.passives.push_back(effect.passive);
            found = true;
            break;
        }
        anyFound = anyFound || found;
    }
    return anyFound;
}
}
