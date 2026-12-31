#include "DelveCore/Cards.h"

#include "DelveCore/PlayerTurn.h"
#include "SpecReader.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <utility>

namespace delve
{
namespace
{
bool Contains(const std::vector<std::string>& names, std::string_view name)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

bool Answers(const ItemSpec& item, const std::vector<std::string>& anyOf)
{
    return std::any_of(anyOf.begin(), anyOf.end(), [&item](const std::string& word)
        { return item.id == word || item.proficiency == word || Contains(item.tags, word); });
}

// "a", "a or b", "a, b or c"
std::string Either(const std::vector<std::string>& names, bool areIds)
{
    std::string text;
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        text += i == 0 ? "" : i + 1 == names.size() ? " or " : ", ";
        text += areIds ? DisplayName(names[i]) : names[i];
    }
    return text;
}

std::string Whole(double value) { return std::to_string(static_cast<int>(value)); }

const char* StatName(Stat stat)
{
    switch (stat)
    {
    case Stat::Strength: return "Strength";
    case Stat::Agility: return "Agility";
    case Stat::Perception: return "Perception";
    case Stat::Toughness: return "Toughness";
    case Stat::Intellect: return "Intellect";
    default: return "Presence";
    }
}

double DamagePerPoint(const ActionSpec& action) { return action.damage * action.count / std::max(1, action.cost); }

// The basic attack a weapon card starts from: the strongest one that answers its gear requirement.
const ActionSpec* WeaponAttack(const CardSpec& card, const UnitSpec& unit)
{
    const ActionSpec* best = nullptr;
    for (const Requirement& need : card.needs)
    {
        for (const ItemSpec& item : unit.equipment)
        {
            if (need.kind != Requirement::Kind::Gear || !item.hasAction || !Answers(item, need.anyOf))
            {
                continue;
            }
            // Not the item's own copy, because milestones and the like have improved the unit's.
            const auto attack = std::find_if(unit.actions.begin(), unit.actions.end(), [&item](const ActionSpec& action)
                { return action.id == item.id && !action.followsAttack && IsAttack(action.kind); });
            if (attack != unit.actions.end() && (best == nullptr || DamagePerPoint(*attack) > DamagePerPoint(*best)))
            {
                best = &*attack;
            }
        }
    }
    return best;
}

}

bool ReadNeeds(ObjectReader& owner, std::string_view source, const UnitCatalog& units, bool canNeedStats, std::vector<Requirement>& out,
    std::string& error)
{
    const JsonValue* list = owner.Optional("needs", JsonValue::Type::Array, "a list");
    if (list == nullptr)
    {
        return owner.Ok();
    }
    for (const JsonValue& entry : list->items)
    {
        ObjectReader reader(entry, source, error);
        Requirement need;
        const bool isGear = entry.Find("gear") != nullptr;
        const bool isClass = entry.Find("class") != nullptr;
        const bool isSubclass = entry.Find("subclass") != nullptr;
        const bool isStat = entry.Find("stat") != nullptr;
        if (reader.Ok() && int{isGear} + int{isClass} + int{isSubclass} + int{isStat} != 1)
        {
            return reader.Fail(entry.line, "a requirement needs exactly one of \"gear\", \"class\", \"subclass\" or \"stat\"");
        }
        if (isStat)
        {
            need.kind = Requirement::Kind::Stat;
            reader.Choice<Stat>("stat", need.stat, kStats);
            reader.Number("minimum", need.minimum, 1.0, 100.0, true);
            if (reader.Ok() && !canNeedStats)
            {
                return reader.Fail(entry.line, "a stat can only be needed by a part, so a low one never makes the whole card useless");
            }
        }
        else
        {
            need.kind = isGear ? Requirement::Kind::Gear : isClass ? Requirement::Kind::Class : Requirement::Kind::Subclass;
            ReadNames(reader, isGear ? "gear" : isClass ? "class" : "subclass", need.anyOf);
            for (const std::string& name : need.anyOf)
            {
                const UnitSpec* unit = units.Find(name);
                const bool isKnown = isGear ? std::any_of(units.items.begin(), units.items.end(),
                                                  [&name](const ItemSpec& item) { return Answers(item, {name}); })
                    : isClass               ? units.FindClass(name) != nullptr
                                            : unit != nullptr && !unit->classId.empty();
                if (!isKnown)
                {
                    return reader.Fail(entry.line, "nothing answers to \"" + name + "\"");
                }
            }
            if (reader.Ok() && need.anyOf.empty())
            {
                return reader.Fail(entry.line, "a requirement needs at least one name");
            }
        }
        if (!reader.Finish())
        {
            return false;
        }
        out.push_back(std::move(need));
    }
    return owner.Ok();
}

namespace
{
bool ReadChange(const JsonValue& value, std::string_view source, CardChange& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (value.Find("extraDamage") != nullptr)
    {
        out.kind = CardChange::Kind::Extra;
        reader.Number("extraDamage", out.add, 0.0, 1000.0, true);
        reader.Choice<DamageType>("extraType", out.type, kDamageTypes);
        return reader.Finish();
    }
    if (value.Find("damageType") != nullptr)
    {
        out.kind = CardChange::Kind::Type;
        reader.Choice<DamageType>("damageType", out.type, kDamageTypes);
        return reader.Finish();
    }
    if (value.Find("becomes") != nullptr)
    {
        reader.Choice<CardChange::Kind>("becomes", out.kind, {{"oneShot", CardChange::Kind::OneShot}, {"explosive", CardChange::Kind::Explosive}});
        return reader.Finish();
    }
    reader.Text("field", out.field);
    reader.Number("scale", out.scale, 0.0, 100.0, false);
    reader.Number("add", out.add, -1000.0, 1000.0, false);
    ActionSpec any;
    if (reader.Ok() && !ChangeAction(any, out.field, out.scale, out.add))
    {
        return reader.Fail(value.line, "nothing called \"" + out.field + "\" to change");
    }
    return reader.Finish();
}

bool ReadPart(const JsonValue& value, std::string_view source, const UnitCatalog& units, CardPart& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("text", out.text);
    reader.Whole("wakesAt", out.wakesAt, 1, 20, false);
    if (!ReadNeeds(reader, source, units, true, out.needs, error))
    {
        return false;
    }
    if (const JsonValue* changes = reader.Required("changes", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& change : changes->items)
        {
            if (!ReadChange(change, source, out.changes.emplace_back(), error))
            {
                return false;
            }
        }
    }
    return reader.Finish();
}

bool ReadCard(const JsonValue& value, std::string_view source, const UnitCatalog& units, CardSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    reader.Number("power", out.power, 1.0, 100.0, false);
    if (!ReadNeeds(reader, source, units, false, out.needs, error))
    {
        return false;
    }
    reader.Flag("usesWeapon", out.usesWeapon);
    if (out.usesWeapon)
    {
        reader.Whole("cost", out.cost, 1, 3, true);
        const bool hasGear = std::any_of(out.needs.begin(), out.needs.end(),
            [](const Requirement& need) { return need.kind == Requirement::Kind::Gear; });
        if (reader.Ok() && !hasGear)
        {
            return reader.Fail(value.line, "\"" + out.id + "\" uses a weapon, so it has to need one");
        }
    }
    else if (const JsonValue* action = reader.Required("action", JsonValue::Type::Object, "an object"))
    {
        if (!ReadAction(*action, source, out.action, error, false))
        {
            return false;
        }
        out.cost = out.action.cost;
        if (out.action.kind == ActionKind::Summon)
        {
            const UnitSpec* summon = units.Find(out.action.summons);
            if (summon == nullptr || !summon->isConstruct)
            {
                return reader.Fail(action->line, "\"" + out.id + "\" must summon a construct");
            }
            out.action.summonSpec = std::make_shared<const UnitSpec>(*summon);
        }
    }
    if (const JsonValue* parts = reader.Optional("parts", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& part : parts->items)
        {
            if (!ReadPart(part, source, units, out.parts.emplace_back(), error))
            {
                return false;
            }
        }
    }
    return reader.Finish();
}

bool ReadDeck(const JsonValue& value, std::string_view source, const UnitCatalog& units, const CardCatalog& cards, DeckSpec& out,
    std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("unit", out.unit);
    const UnitSpec* unit = units.Find(out.unit);
    if (reader.Ok() && unit == nullptr)
    {
        return reader.Fail(value.line, "unknown unit \"" + out.unit + "\"");
    }
    const JsonValue* list = reader.Required("cards", JsonValue::Type::Object, "an object");
    if (list == nullptr)
    {
        return false;
    }
    for (std::size_t i = 0; i < list->keys.size(); ++i)
    {
        const int line = list->items[i].line;
        const std::shared_ptr<const CardSpec> card = cards.Find(list->keys[i]);
        if (card == nullptr)
        {
            return reader.Fail(line, "unknown card \"" + list->keys[i] + "\"");
        }
        // Later decks may hold cards for other gear, but a starter deck has to work with what the unit starts with.
        if (const std::string problem = WhyNotPlayable(*card, *unit); !problem.empty())
        {
            return reader.Fail(line, "\"" + out.unit + "\" can't play \"" + card->id + "\": " + problem);
        }
        const double copies = list->items[i].number;
        if (list->items[i].type != JsonValue::Type::Number || copies < 1.0 || copies > kDeckSize || copies != static_cast<int>(copies))
        {
            return reader.Fail(line, "the number of copies must be a whole number of at least 1");
        }
        out.cards.insert(out.cards.end(), static_cast<std::size_t>(copies), card);
    }
    if (out.cards.size() != static_cast<std::size_t>(kDeckSize))
    {
        return reader.Fail(value.line, "the deck for \"" + out.unit + "\" has " + std::to_string(out.cards.size()) + " cards instead of " +
            std::to_string(kDeckSize));
    }
    return reader.Finish();
}
}

std::shared_ptr<const CardSpec> CardCatalog::Find(std::string_view id) const
{
    const auto found = std::find_if(cards.begin(), cards.end(), [id](const auto& card) { return card->id == id; });
    return found != cards.end() ? *found : nullptr;
}

std::shared_ptr<const DeckSpec> CardCatalog::FindDeck(std::string_view unit) const
{
    const auto found = std::find_if(decks.begin(), decks.end(), [unit](const auto& deck) { return deck->unit == unit; });
    return found != decks.end() ? *found : nullptr;
}

bool LoadCards(std::string_view json, std::string_view source, const UnitCatalog& units, CardCatalog& out, std::string& error)
{
    JsonValue root;
    if (!ParseJson(json, source, root, error))
    {
        return false;
    }
    CardCatalog loaded;
    ObjectReader reader(root, source, error);
    if (const JsonValue* cards = reader.Required("cards", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& entry : cards->items)
        {
            CardSpec card;
            if (!ReadCard(entry, source, units, card, error))
            {
                return false;
            }
            if (loaded.Find(card.id) != nullptr)
            {
                return reader.Fail(entry.line, "card \"" + card.id + "\" appears twice");
            }
            loaded.cards.push_back(std::make_shared<const CardSpec>(std::move(card)));
        }
    }
    if (const JsonValue* decks = reader.Optional("decks", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& entry : decks->items)
        {
            DeckSpec deck;
            if (!ReadDeck(entry, source, units, loaded, deck, error))
            {
                return false;
            }
            loaded.decks.push_back(std::make_shared<const DeckSpec>(std::move(deck)));
        }
    }
    if (!reader.Finish())
    {
        return false;
    }
    out = std::move(loaded);
    return true;
}

namespace
{
// Writes one flat JSON object after another, leaving out whatever has its usual value.
class LineWriter
{
public:
    void Open(const char* name = nullptr, char bracket = '{')
    {
        Name(name);
        text += bracket;
        isFirst = true;
    }

    void Close(char bracket = '}')
    {
        text += bracket;
        isFirst = false;
    }

    void Number(const char* name, double value, double usual = -12345.0)
    {
        if (value != usual)
        {
            char digits[32];
            std::snprintf(digits, sizeof(digits), "%.10g", value);
            Name(name);
            text += digits;
        }
    }

    void Text(const char* name, std::string_view value)
    {
        Name(name);
        text += '"';
        text += value; // names and descriptions never hold quotes or line breaks
        text += '"';
    }

    void Flag(const char* name, bool value)
    {
        if (value)
        {
            Name(name);
            text += "true";
        }
    }

    std::string text;

private:
    void Name(const char* name)
    {
        text += isFirst ? "" : ", ";
        isFirst = false;
        if (name != nullptr)
        {
            text += '"';
            text += name;
            text += "\": ";
        }
    }

    bool isFirst = true;
};

template <typename Kind>
std::string_view NameIn(std::initializer_list<std::pair<std::string_view, Kind>> names, Kind kind)
{
    const auto found = std::find_if(names.begin(), names.end(), [kind](const auto& entry) { return entry.second == kind; });
    return found != names.end() ? found->first : std::string_view{};
}

void WriteNeeds(LineWriter& out, const std::vector<Requirement>& needs)
{
    if (needs.empty())
    {
        return;
    }
    out.Open("needs", '[');
    for (const Requirement& need : needs)
    {
        out.Open();
        if (need.kind == Requirement::Kind::Stat)
        {
            out.Text("stat", NameIn(kStats, need.stat));
            out.Number("minimum", need.minimum);
        }
        else
        {
            out.Open(need.kind == Requirement::Kind::Gear ? "gear" : need.kind == Requirement::Kind::Class ? "class" : "subclass", '[');
            for (const std::string& name : need.anyOf)
            {
                out.Text(nullptr, name);
            }
            out.Close(']');
        }
        out.Close();
    }
    out.Close(']');
}

void WriteAction(LineWriter& out, const ActionSpec& action)
{
    const ActionSpec usual;
    out.Open("action");
    out.Text("kind", NameIn(kActionKinds, action.kind));
    if (action.damageType != usual.damageType)
    {
        out.Text("damageType", NameIn(kDamageTypes, action.damageType));
    }
    if (action.lingerType != usual.lingerType)
    {
        out.Text("lingerType", NameIn(kDamageTypes, action.lingerType));
    }
    if (action.extraType != usual.extraType)
    {
        out.Text("extraType", NameIn(kDamageTypes, action.extraType));
    }
    out.Number("cost", action.cost);
    out.Flag("oncePerTurn", action.oncePerTurn);
    out.Number("range", action.range, usual.range);
    out.Number("damage", action.damage, usual.damage);
    out.Number("count", action.count, usual.count);
    out.Number("coneScale", action.coneScale, usual.coneScale);
    out.Number("push", action.push, usual.push);
    out.Number("amount", action.amount, usual.amount);
    out.Number("radius", action.radius, usual.radius);
    out.Number("rounds", action.rounds, usual.rounds);
    out.Number("arcDegrees", action.arcDegrees, usual.arcDegrees);
    out.Number("behindScale", action.behindScale, usual.behindScale);
    out.Flag("ignoresArmor", action.ignoresArmor);
    out.Number("lingerShare", action.lingerShare, usual.lingerShare);
    out.Number("lingerTurns", action.lingerTurns, usual.lingerTurns);
    out.Number("aimPenalty", action.aimPenalty, usual.aimPenalty);
    out.Number("moveScale", action.moveScale, usual.moveScale);
    out.Number("exposeScale", action.exposeScale, usual.exposeScale);
    out.Number("weakenShare", action.weakenShare, usual.weakenShare);
    out.Number("fragments", action.fragments, usual.fragments);
    out.Number("fragmentShare", action.fragmentShare, usual.fragmentShare);
    out.Number("dazes", action.dazes, usual.dazes);
    out.Number("pierces", action.pierces, usual.pierces);
    out.Number("alsoEmpowers", action.alsoEmpowers, usual.alsoEmpowers);
    out.Flag("drawsFire", action.drawsFire);
    out.Flag("aroundUser", action.aroundUser);
    out.Flag("shattersSummon", action.shattersSummon);
    out.Flag("everyoneSeen", action.everyoneSeen);
    out.Flag("turnsTarget", action.turnsTarget);
    out.Number("extraDamage", action.extraDamage, usual.extraDamage);
    out.Number("repeats", action.repeats, usual.repeats);
    out.Number("charge", action.charge, usual.charge);
    if (!action.summons.empty())
    {
        out.Text("summons", action.summons);
    }
    out.Close();
}
}

std::string WriteCard(const CardSpec& card)
{
    LineWriter out;
    out.Open();
    out.Text("id", card.id);
    out.Number("power", card.power, kStarterPower);
    WriteNeeds(out, card.needs);
    if (card.usesWeapon)
    {
        out.Flag("usesWeapon", true);
        out.Number("cost", card.cost);
    }
    else
    {
        WriteAction(out, card.action);
    }
    if (!card.parts.empty())
    {
        out.Open("parts", '[');
        for (const CardPart& part : card.parts)
        {
            out.Open();
            out.Text("text", part.text);
            out.Number("wakesAt", part.wakesAt, 1);
            WriteNeeds(out, part.needs);
            out.Open("changes", '[');
            for (const CardChange& change : part.changes)
            {
                out.Open();
                switch (change.kind)
                {
                case CardChange::Kind::Type: out.Text("damageType", NameIn(kDamageTypes, change.type)); break;
                case CardChange::Kind::Extra:
                    out.Number("extraDamage", change.add);
                    out.Text("extraType", NameIn(kDamageTypes, change.type));
                    break;
                case CardChange::Kind::OneShot: out.Text("becomes", "oneShot"); break;
                case CardChange::Kind::Explosive: out.Text("becomes", "explosive"); break;
                case CardChange::Kind::Number:
                    out.Text("field", change.field);
                    out.Number("scale", change.scale, 1.0);
                    out.Number("add", change.add, 0.0);
                    break;
                }
                out.Close();
            }
            out.Close(']');
            out.Close();
        }
        out.Close(']');
    }
    out.Close();
    return out.text;
}

std::string WhyNotMet(const Requirement& need, const UnitSpec& unit)
{
    switch (need.kind)
    {
    case Requirement::Kind::Gear:
        return std::any_of(unit.equipment.begin(), unit.equipment.end(), [&need](const ItemSpec& item) { return Answers(item, need.anyOf); })
            ? ""
            : "Needs equipment: " + Either(need.anyOf, false);
    case Requirement::Kind::Class: return Contains(need.anyOf, unit.classId) ? "" : "Only for the " + Either(need.anyOf, true) + " class";
    case Requirement::Kind::Subclass: return Contains(need.anyOf, unit.id) ? "" : "Only for the " + Either(need.anyOf, true);
    case Requirement::Kind::Stat:
        return StatOf(unit, need.stat) >= need.minimum
            ? ""
            : "Needs " + Whole(need.minimum) + " " + StatName(need.stat) + ", has " + Whole(StatOf(unit, need.stat));
    }
    return "";
}

std::string WhyNotPlayable(const CardSpec& card, const UnitSpec& unit)
{
    for (const Requirement& need : card.needs)
    {
        if (std::string problem = WhyNotMet(need, unit); !problem.empty())
        {
            return problem;
        }
    }
    return card.usesWeapon && WeaponAttack(card, unit) == nullptr ? "Needs a weapon with a basic attack" : "";
}

bool CanPutInDeck(const CardSpec& card, const UnitSpec& unit)
{
    return std::all_of(card.needs.begin(), card.needs.end(),
        [&unit](const Requirement& need) { return need.kind == Requirement::Kind::Gear || WhyNotMet(need, unit).empty(); });
}

std::string WhyAsleep(const CardPart& part, const UnitSpec& unit)
{
    if (unit.level < part.wakesAt)
    {
        return "Wakes at level " + std::to_string(part.wakesAt);
    }
    for (const Requirement& need : part.needs)
    {
        if (std::string problem = WhyNotMet(need, unit); !problem.empty())
        {
            return problem;
        }
    }
    return "";
}

ActionSpec MakeCardAction(const CardSpec& card, const UnitSpec& unit)
{
    ActionSpec action = card.action;
    if (const ActionSpec* weapon = card.usesWeapon ? WeaponAttack(card, unit) : nullptr)
    {
        // Cards are priced against one action point of the weapon's basic attack.
        action = *weapon;
        action.damage /= std::max(1, weapon->cost);
        action.oncePerTurn = false;
        action.cooldown = 0;
    }
    action.id = card.id;
    action.tag = "card";
    action.cost = card.cost;
    action.usesPerFight = 1;
    action.blocked = WhyNotPlayable(card, unit);
    for (const CardPart& part : card.parts)
    {
        if (!WhyAsleep(part, unit).empty())
        {
            continue;
        }
        for (const CardChange& change : part.changes)
        {
            switch (change.kind)
            {
            case CardChange::Kind::Number: ChangeAction(action, change.field, change.scale, change.add); break;
            case CardChange::Kind::Type:
                action.damageType = change.type;
                action.lingerType = DamageType::Plain;
                break;
            case CardChange::Kind::Extra:
                action.extraDamage += change.add;
                action.extraType = change.type;
                break;
            case CardChange::Kind::OneShot:
            case CardChange::Kind::Explosive:
                action.damage *= action.count;
                action.count = 1;
                action.kind = change.kind == CardChange::Kind::Explosive ? ActionKind::Blast : action.kind;
                break;
            }
        }
    }
    return action;
}

std::vector<std::string> DescribeCard(const CardSpec& card, const UnitSpec& unit)
{
    std::vector<std::string> lines;
    const UnitSpec nobody; // meets no requirement, so it gives the wording for each
    for (const Requirement& need : card.needs)
    {
        lines.push_back(WhyNotMet(need, nobody));
    }
    if (card.needs.empty())
    {
        lines.push_back("Anyone can use it");
    }
    for (const CardPart& part : card.parts)
    {
        const std::string asleep = WhyAsleep(part, unit);
        lines.push_back(asleep.empty() ? "+ " + part.text : "Asleep: " + part.text + " (" + asleep + ")");
    }
    return lines;
}

void GiveStarterDeck(UnitSpec& unit, const CardCatalog& cards)
{
    unit.deck = cards.FindDeck(unit.id);
    unit.spentCards.clear();
}
}
