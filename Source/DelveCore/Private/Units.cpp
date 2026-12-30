#include "DelveCore/Units.h"

#include "SpecReader.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <utility>

namespace delve
{
bool ReadAction(const JsonValue& value, std::string_view source, ActionSpec& out, std::string& error, bool isNamed)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    if (isNamed)
    {
        reader.Text("id", out.id);
    }
    reader.Choice<ActionKind>("kind", out.kind,
        {{"projectile", ActionKind::Projectile}, {"melee", ActionKind::Melee}, {"shield", ActionKind::Shield},
            {"mark", ActionKind::Mark}, {"raiseWall", ActionKind::RaiseWall}, {"hazard", ActionKind::Hazard},
            {"helpUp", ActionKind::HelpUp}, {"challenge", ActionKind::Challenge},
            {"mind", ActionKind::Mind}, {"blast", ActionKind::Blast}, {"shove", ActionKind::Shove}, {"heal", ActionKind::Heal},
            {"empower", ActionKind::Empower}, {"rush", ActionKind::Rush}, {"hide", ActionKind::Hide},
            {"suppress", ActionKind::Suppress}, {"sanctuary", ActionKind::Sanctuary}, {"catalyze", ActionKind::Catalyze},
            {"summon", ActionKind::Summon}, {"analyze", ActionKind::Analyze}});
    if (value.Find("damageType") != nullptr)
    {
        reader.Choice<DamageType>("damageType", out.damageType, kDamageTypes);
    }
    if (value.Find("lingerType") != nullptr)
    {
        reader.Choice<DamageType>("lingerType", out.lingerType, kDamageTypes);
    }
    const auto isOneOf = [&out](std::initializer_list<ActionKind> kinds)
    { return std::find(kinds.begin(), kinds.end(), out.kind) != kinds.end(); };
    const bool attacks = isOneOf({ActionKind::Projectile, ActionKind::Melee, ActionKind::Hazard, ActionKind::Mind, ActionKind::Blast});
    const bool gives = isOneOf({ActionKind::Shield, ActionKind::HelpUp, ActionKind::Heal, ActionKind::Empower, ActionKind::Rush,
        ActionKind::Hide, ActionKind::Sanctuary, ActionKind::Analyze});
    const bool sized = isOneOf({ActionKind::Hazard, ActionKind::RaiseWall, ActionKind::Challenge, ActionKind::Blast,
        ActionKind::Suppress, ActionKind::Sanctuary});
    const bool isRanged = !isOneOf({ActionKind::Challenge, ActionKind::Rush, ActionKind::Sanctuary});
    if (value.Find("tag") != nullptr)
    {
        reader.Text("tag", out.tag);
    }
    reader.Whole("cost", out.cost, 0, 3, true);
    reader.Flag("oncePerTurn", out.oncePerTurn);
    reader.Flag("followsAttack", out.followsAttack);
    if (out.cost == 0 && !out.oncePerTurn)
    {
        return reader.Fail(value.line, "a free action must be \"oncePerTurn\"");
    }
    reader.Flag("ignoresChallenge", out.ignoresChallenge);
    reader.Whole("usesPerFight", out.usesPerFight, 1, 100, false);
    reader.Number("range", out.range, 0.1, 60.0, isRanged);
    reader.Number("damage", out.damage, 0.0, 1000.0, attacks);
    reader.Whole("count", out.count, 1, 50, false);
    reader.Number("coneScale", out.coneScale, 0.0, 10.0, false);
    reader.Number("push", out.push, -20.0, 20.0, false); // negative pulls, for a blast
    reader.Number("amount", out.amount, 0.0, 1000.0, gives);
    reader.Number("radius", out.radius, 0.1, 20.0, sized);
    reader.Whole("rounds", out.rounds, 1, 20, out.kind == ActionKind::Hazard);
    reader.Number("arcDegrees", out.arcDegrees, 0.0, 360.0, false);
    reader.Number("behindScale", out.behindScale, 1.0, 10.0, false);
    reader.Flag("ignoresArmor", out.ignoresArmor);
    reader.Number("lingerShare", out.lingerShare, 0.0, 10.0, false);
    reader.Whole("lingerTurns", out.lingerTurns, 1, 20, out.lingerShare > 0.0);
    reader.Number("absorbedShare", out.absorbedShare, 0.0, 1.0, false);
    reader.Number("streakShare", out.streakShare, 0.0, 10.0, false);
    reader.Number("aimPenalty", out.aimPenalty, 1.0, 10.0, out.kind == ActionKind::Suppress);
    reader.Number("moveScale", out.moveScale, 0.0, 1.0, false);
    reader.Number("exposeScale", out.exposeScale, 1.0, 10.0, false);
    reader.Number("splashShare", out.splashShare, 0.0, 10.0, false);
    reader.Number("splashRadius", out.splashRadius, 0.0, 20.0, out.splashShare > 0.0);
    reader.Number("weakenShare", out.weakenShare, 0.0, 1.0, false);
    reader.Whole("dazes", out.dazes, 0, 5, false);
    reader.Whole("pierces", out.pierces, 0, 20, false);
    reader.Number("healAllyShare", out.healAllyShare, 0.0, 10.0, false);
    reader.Number("healSelfShare", out.healSelfShare, 0.0, 10.0, false);
    reader.Number("alsoEmpowers", out.alsoEmpowers, 0.0, 1000.0, false);
    reader.Flag("needsCover", out.needsCover);
    reader.Flag("drawsFire", out.drawsFire);
    reader.Flag("aroundUser", out.aroundUser);
    reader.Number("charge", out.charge, 0.0, 30.0, false);
    reader.Whole("cooldown", out.cooldown, 1, 20, false);
    if (out.kind == ActionKind::Summon)
    {
        reader.Text("summons", out.summons);
    }
    return reader.Finish();
}

void ReadNames(ObjectReader& reader, std::string_view name, std::vector<std::string>& out, bool canRepeat)
{
    if (const JsonValue* list = reader.Optional(name, JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& entry : list->items)
        {
            if (entry.type != JsonValue::Type::String)
            {
                reader.Fail(entry.line, "\"" + std::string(name) + "\" must be a list of names");
                return;
            }
            if (canRepeat || std::find(out.begin(), out.end(), entry.text) == out.end())
            {
                out.push_back(entry.text);
            }
        }
    }
}

namespace
{
bool ReadReaction(ObjectReader& owner, std::string_view source, std::optional<ReactionSpec>& out, std::string& error)
{
    const JsonValue* reaction = owner.Optional("reaction", JsonValue::Type::Object, "an object");
    if (reaction == nullptr)
    {
        return owner.Ok();
    }
    ReactionSpec read;
    ObjectReader reader(*reaction, source, error);
    reader.Text("id", read.id);
    reader.Choice<ReactionKind>("kind", read.kind,
        {{"self", ReactionKind::Self}, {"selfProjectile", ReactionKind::SelfProjectile}, {"selfOrAlly", ReactionKind::SelfOrAlly},
            {"block", ReactionKind::Block}, {"opportunity", ReactionKind::Opportunity}});
    reader.Number("reduction", read.reduction, 0.0, 1000.0, read.kind != ReactionKind::Opportunity);
    reader.Number("range", read.range, 0.0, 60.0, read.kind == ReactionKind::SelfOrAlly);
    out = read;
    return reader.Finish();
}

bool ReadResistances(ObjectReader& owner, std::string_view source, Resistances& out, std::string& error)
{
    const JsonValue* list = owner.Optional("resist", JsonValue::Type::Object, "an object");
    if (list == nullptr)
    {
        return owner.Ok();
    }
    ObjectReader reader(*list, source, error);
    for (const auto& [name, type] : kDamageTypes)
    {
        reader.Number(name, out[static_cast<std::size_t>(type)], -2.0, 1.0, false);
    }
    return reader.Finish();
}

bool ReadItem(const JsonValue& value, std::string_view source, ItemSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    reader.Text("slot", out.slot);
    if (value.Find("alternateSlot") != nullptr)
    {
        reader.Text("alternateSlot", out.alternateSlot);
    }
    reader.Flag("twoHanded", out.twoHanded);
    reader.Text("proficiency", out.proficiency);
    ReadNames(reader, "tags", out.tags);
    reader.Number("armor", out.armor, 0.0, 1000.0, false);
    reader.Number("carriedShieldHealth", out.carriedShieldHealth, 0.0, 100000.0, false);
    reader.Number("moveMeters", out.moveMeters, -10.0, 10.0, false);
    if (!ReadResistances(reader, source, out.resist, error))
    {
        return false;
    }
    if (const JsonValue* action = reader.Optional("action", JsonValue::Type::Object, "an object"))
    {
        out.hasAction = true;
        if (!ReadAction(*action, source, out.action, error, false))
        {
            return false;
        }
        out.action.id = out.id;
        // The words every weapon answers to, so the data doesn't have to repeat them.
        const bool isWeapon = out.slot == kMainHand || out.slot == kOffHand || out.slot == "secondary";
        if (isWeapon && (out.action.kind == ActionKind::Melee || out.action.kind == ActionKind::Projectile))
        {
            out.tags.push_back(out.action.kind == ActionKind::Melee ? "melee weapon" : "ranged weapon");
        }
    }
    if (out.twoHanded)
    {
        out.tags.push_back("two-handed weapon");
    }
    if (out.slot == "gadget")
    {
        out.tags.push_back("gadget");
    }
    if (const JsonValue* extras = reader.Optional("extraActions", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& extra : extras->items)
        {
            if (!ReadAction(extra, source, out.extraActions.emplace_back(), error))
            {
                return false;
            }
        }
    }
    return ReadReaction(reader, source, out.reaction, error) && reader.Finish();
}

bool ReadClass(const JsonValue& value, std::string_view source, ClassSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    ReadNames(reader, "proficiencies", out.proficiencies);
    ReadNames(reader, "slots", out.slots);
    if (const JsonValue* actions = reader.Optional("actions", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& action : actions->items)
        {
            if (!ReadAction(action, source, out.actions.emplace_back(), error))
            {
                return false;
            }
        }
    }
    return ReadReaction(reader, source, out.reaction, error) && reader.Finish();
}

bool ReadUnit(const JsonValue& value, std::string_view source, const UnitCatalog& known, UnitSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    if (const JsonValue* className = reader.Optional("class", JsonValue::Type::String, "text"))
    {
        const ClassSpec* base = known.FindClass(className->text);
        if (base == nullptr)
        {
            return reader.Fail(className->line, "unknown class \"" + className->text + "\"");
        }
        out.classId = base->id;
        if (base->reaction)
        {
            out.reactions.push_back(*base->reaction);
        }
        out.actions = base->actions;
        out.proficiencies = base->proficiencies;
        out.slots = base->slots;
    }
    ReadNames(reader, "proficiencies", out.proficiencies);
    ReadNames(reader, "slots", out.slots);
    reader.Number("health", out.health, 1.0, 100000.0, true);
    reader.Number("moveMeters", out.moveMeters, 0.0, 30.0, true);
    reader.Number("perception", out.perception, 0.0, 100.0, true);
    if (const JsonValue* stats = reader.Optional("stats", JsonValue::Type::Object, "an object"))
    {
        ObjectReader inner(*stats, source, error);
        for (const auto& [name, stat] : kStats)
        {
            if (stat != Stat::Perception) // it has a field of its own, because aiming needs it
            {
                inner.Number(name, out.stats[static_cast<std::size_t>(stat)], 0.0, 100.0, false);
            }
        }
        if (!inner.Finish())
        {
            return false;
        }
    }
    reader.Number("initiative", out.initiative, 0.0, 100.0, true);
    reader.Whole("actionPoints", out.actionPoints, 1, 10, true);
    reader.Number("armor", out.armor, 0.0, 1000.0, false);
    reader.Number("carriedShieldHealth", out.carriedShieldHealth, 0.0, 100000.0, false);
    reader.Number("energyShield", out.energyShield, 0.0, 100000.0, false);
    reader.Flag("isLiving", out.isLiving);
    if (!ReadResistances(reader, source, out.resist, error))
    {
        return false;
    }
    reader.Flag("canBeHelpedUp", out.canBeHelpedUp);
    reader.Flag("isConstruct", out.isConstruct);
    std::optional<ReactionSpec> own;
    if (!ReadReaction(reader, source, own, error))
    {
        return false;
    }
    if (own)
    {
        out.reactions.push_back(*own);
    }
    if (const JsonValue* actions = reader.Required("actions", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& action : actions->items)
        {
            if (!ReadAction(action, source, out.actions.emplace_back(), error))
            {
                return false;
            }
        }
    }
    std::vector<std::string> gear;
    ReadNames(reader, "equipment", gear);
    for (const std::string& id : gear)
    {
        const ItemSpec* item = known.FindItem(id);
        if (item == nullptr)
        {
            return reader.Fail(value.line, "unknown item \"" + id + "\"");
        }
        const std::size_t before = out.equipment.size();
        if (!Equip(out, *item) || out.equipment.size() != before + 1) // it must not have pushed something else out
        {
            return reader.Fail(value.line, "\"" + out.id + "\" can't equip \"" + id + "\": it needs a free " + item->slot +
                " slot and proficiency with " + item->proficiency);
        }
    }
    return reader.Finish();
}
}

double StatOf(const UnitSpec& unit, Stat stat)
{
    return stat == Stat::Perception ? unit.perception : unit.stats[static_cast<std::size_t>(stat)];
}

const ItemSpec* UnitCatalog::FindItem(std::string_view id) const
{
    const auto found = std::find_if(items.begin(), items.end(), [id](const ItemSpec& item) { return item.id == id; });
    return found != items.end() ? &*found : nullptr;
}

const ClassSpec* UnitCatalog::FindClass(std::string_view id) const
{
    const auto found = std::find_if(classes.begin(), classes.end(), [id](const ClassSpec& base) { return base.id == id; });
    return found != classes.end() ? &*found : nullptr;
}

bool Equip(UnitSpec& unit, const ItemSpec& item)
{
    const auto has = [](const std::vector<std::string>& names, const std::string& name)
    { return std::find(names.begin(), names.end(), name) != names.end(); };
    const std::string slot = has(unit.slots, item.slot) ? item.slot : item.alternateSlot;
    if (!has(unit.slots, slot) || !has(unit.proficiencies, item.proficiency))
    {
        return false;
    }
    for (std::size_t i = unit.equipment.size(); i-- > 0;)
    {
        const ItemSpec worn = unit.equipment[i];
        const bool handsFull = (item.twoHanded && worn.slot == kOffHand) || (slot == kOffHand && worn.twoHanded && worn.slot == kMainHand);
        if (worn.slot != slot && !handsFull)
        {
            continue;
        }
        unit.armor -= worn.armor;
        unit.carriedShieldHealth -= worn.carriedShieldHealth;
        unit.moveMeters -= worn.moveMeters;
        for (std::size_t type = 0; type < unit.resist.size(); ++type)
        {
            unit.resist[type] -= worn.resist[type];
        }
        std::erase_if(unit.actions, [&worn](const ActionSpec& action)
        {
            return (worn.hasAction && action.id == worn.id) || std::any_of(worn.extraActions.begin(), worn.extraActions.end(),
                [&action](const ActionSpec& extra) { return extra.id == action.id; });
        });
        std::erase_if(unit.reactions,
            [&worn](const ReactionSpec& reaction) { return worn.reaction && worn.reaction->id == reaction.id; });
        unit.equipment.erase(unit.equipment.begin() + static_cast<std::ptrdiff_t>(i));
    }
    unit.armor += item.armor;
    unit.carriedShieldHealth += item.carriedShieldHealth;
    unit.moveMeters += item.moveMeters;
    for (std::size_t type = 0; type < unit.resist.size(); ++type)
    {
        unit.resist[type] += item.resist[type];
    }
    if (item.hasAction)
    {
        unit.actions.push_back(item.action);
        unit.actions.back().tag = slot;
    }
    for (const ActionSpec& extra : item.extraActions)
    {
        unit.actions.push_back(extra);
        unit.actions.back().tag = slot;
    }
    if (item.reaction)
    {
        unit.reactions.push_back(*item.reaction);
    }
    unit.equipment.push_back(item);
    unit.equipment.back().slot = slot;
    return true;
}

const UnitSpec* UnitCatalog::Find(std::string_view id) const
{
    for (const UnitSpec& unit : units)
    {
        if (unit.id == id)
        {
            return &unit;
        }
    }
    return nullptr;
}

bool LoadUnitCatalog(std::string_view json, std::string_view source, UnitCatalog& out, std::string& error)
{
    JsonValue root;
    if (!ParseJson(json, source, root, error))
    {
        return false;
    }
    UnitCatalog loaded;
    ObjectReader reader(root, source, error);
    if (const JsonValue* items = reader.Optional("items", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& item : items->items)
        {
            if (!ReadItem(item, source, loaded.items.emplace_back(), error))
            {
                return false;
            }
        }
    }
    if (const JsonValue* classes = reader.Optional("classes", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& base : classes->items)
        {
            if (!ReadClass(base, source, loaded.classes.emplace_back(), error))
            {
                return false;
            }
        }
    }
    if (const JsonValue* units = reader.Required("units", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& unit : units->items)
        {
            UnitSpec spec;
            if (!ReadUnit(unit, source, loaded, spec, error))
            {
                return false;
            }
            if (loaded.Find(spec.id) != nullptr)
            {
                return reader.Fail(unit.line, "unit \"" + spec.id + "\" appears twice");
            }
            loaded.units.push_back(std::move(spec));
        }
    }
    // Constructs can be listed after the units that summon them.
    for (std::size_t u = 0; u < loaded.units.size(); ++u)
    {
        for (ActionSpec& action : loaded.units[u].actions)
        {
            if (action.kind != ActionKind::Summon)
            {
                continue;
            }
            const UnitSpec* summon = loaded.Find(action.summons);
            const bool summonsAgain = summon != nullptr && std::any_of(summon->actions.begin(), summon->actions.end(),
                [](const ActionSpec& other) { return other.kind == ActionKind::Summon; });
            if (summon == nullptr || !summon->isConstruct || summonsAgain)
            {
                return reader.Fail(root.Find("units")->items[u].line,
                    "\"" + action.id + "\" must summon a construct that summons nothing itself");
            }
            action.summonSpec = std::make_shared<const UnitSpec>(*summon);
        }
    }
    const auto readTeam = [&](std::string_view name, std::vector<std::string>& team)
    {
        if (const JsonValue* list = reader.Required(name, JsonValue::Type::Array, "a list"))
        {
            for (const JsonValue& member : list->items)
            {
                if (loaded.Find(member.text) == nullptr)
                {
                    reader.Fail(member.line, "unknown unit \"" + member.text + "\"");
                    return;
                }
                team.push_back(member.text);
            }
        }
    };
    readTeam("testParty", loaded.testParty);
    readTeam("testEnemies", loaded.testEnemies);
    if (const JsonValue* groups = reader.Optional("enemyGroups", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& entry : groups->items)
        {
            ObjectReader group(entry, source, error);
            EnemyGroup& read = loaded.enemyGroups.emplace_back();
            group.Text("name", read.name);
            ReadNames(group, "units", read.units, true);
            if (!group.Finish())
            {
                return false;
            }
            for (const std::string& unit : read.units)
            {
                if (loaded.Find(unit) == nullptr)
                {
                    return group.Fail(entry.line, "unknown unit \"" + unit + "\"");
                }
            }
        }
    }
    if (!reader.Finish())
    {
        return false;
    }
    out = std::move(loaded);
    return true;
}
}
