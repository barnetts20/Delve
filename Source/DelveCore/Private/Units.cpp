#include "DelveCore/Units.h"

#include "DelveCore/Json.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace delve
{
namespace
{
// Reads fields from one JSON object and remembers the first problem.
class ObjectReader
{
public:
    ObjectReader(const JsonValue& inValue, std::string_view inSource, std::string& inError)
        : value(inValue)
        , source(inSource)
        , error(inError)
    {
        if (value.type != JsonValue::Type::Object)
        {
            Fail(value.line, "expected an object");
        }
    }

    bool Ok() const { return ok; }

    bool Fail(int line, const std::string& problem)
    {
        if (ok)
        {
            error = ErrorAt(source, line, problem);
            ok = false;
        }
        return false;
    }

    const JsonValue* Required(std::string_view name, JsonValue::Type type, const char* typeName)
    {
        const JsonValue* field = Optional(name, type, typeName);
        if (field == nullptr)
        {
            Fail(value.line, "missing field \"" + std::string(name) + "\"");
        }
        return field;
    }

    const JsonValue* Optional(std::string_view name, JsonValue::Type type, const char* typeName)
    {
        used.push_back(name);
        const JsonValue* field = value.Find(name);
        if (field != nullptr && field->type != type)
        {
            Fail(field->line, "\"" + std::string(name) + "\" must be " + typeName);
            return nullptr;
        }
        return field;
    }

    void Number(std::string_view name, double& out, double minimum, double maximum, bool required)
    {
        const JsonValue* field = required ? Required(name, JsonValue::Type::Number, "a number")
                                          : Optional(name, JsonValue::Type::Number, "a number");
        if (field == nullptr)
        {
            return;
        }
        if (field->number < minimum || field->number > maximum)
        {
            Fail(field->line, "\"" + std::string(name) + "\" is out of range");
            return;
        }
        out = field->number;
    }

    void Whole(std::string_view name, int& out, int minimum, int maximum, bool required)
    {
        double number = out;
        Number(name, number, minimum, maximum, required);
        if (number != static_cast<double>(static_cast<int>(number)))
        {
            Fail(value.Find(name)->line, "\"" + std::string(name) + "\" must be a whole number");
            return;
        }
        out = static_cast<int>(number);
    }

    void Flag(std::string_view name, bool& out)
    {
        const JsonValue* field = Optional(name, JsonValue::Type::Boolean, "true or false");
        out = field != nullptr ? field->boolean : out;
    }

    void Text(std::string_view name, std::string& out)
    {
        const JsonValue* field = Required(name, JsonValue::Type::String, "text");
        out = field != nullptr ? field->text : out;
    }

    template <typename Kind>
    void Choice(std::string_view name, Kind& out, std::initializer_list<std::pair<std::string_view, Kind>> choices)
    {
        const JsonValue* field = Required(name, JsonValue::Type::String, "text");
        if (field == nullptr)
        {
            return;
        }
        for (const auto& choice : choices)
        {
            if (choice.first == field->text)
            {
                out = choice.second;
                return;
            }
        }
        Fail(field->line, "unknown " + std::string(name) + " \"" + field->text + "\"");
    }

    // Call last: anything in the file that nobody asked for is probably a typo.
    bool Finish()
    {
        for (std::size_t i = 0; ok && i < value.keys.size(); ++i)
        {
            if (std::find(used.begin(), used.end(), value.keys[i]) == used.end())
            {
                Fail(value.items[i].line, "unknown field \"" + value.keys[i] + "\"");
            }
        }
        return ok;
    }

private:
    const JsonValue& value;
    std::string_view source;
    std::string& error;
    std::vector<std::string_view> used;
    bool ok = true;
};

bool ReadAction(const JsonValue& value, std::string_view source, ActionSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    reader.Choice<ActionKind>("kind", out.kind,
        {{"projectile", ActionKind::Projectile}, {"melee", ActionKind::Melee}, {"shield", ActionKind::Shield},
            {"mark", ActionKind::Mark}, {"raiseWall", ActionKind::RaiseWall}, {"hazard", ActionKind::Hazard},
            {"helpUp", ActionKind::HelpUp}, {"challenge", ActionKind::Challenge}});
    const bool attacks = out.kind == ActionKind::Projectile || out.kind == ActionKind::Melee || out.kind == ActionKind::Hazard;
    const bool sized =
        out.kind == ActionKind::Hazard || out.kind == ActionKind::RaiseWall || out.kind == ActionKind::Challenge;
    reader.Whole("cost", out.cost, 1, 3, true);
    reader.Flag("oncePerTurn", out.oncePerTurn);
    reader.Flag("ignoresChallenge", out.ignoresChallenge);
    reader.Number("range", out.range, 0.1, 60.0, out.kind != ActionKind::Challenge);
    reader.Number("damage", out.damage, 0.0, 1000.0, attacks);
    reader.Whole("count", out.count, 1, 50, false);
    reader.Number("coneScale", out.coneScale, 0.0, 10.0, false);
    reader.Number("push", out.push, 0.0, 20.0, false);
    reader.Number("amount", out.amount, 0.0, 1000.0, out.kind == ActionKind::Shield || out.kind == ActionKind::HelpUp);
    reader.Number("radius", out.radius, 0.1, 20.0, sized);
    reader.Whole("rounds", out.rounds, 1, 20, out.kind == ActionKind::Hazard);
    return reader.Finish();
}

bool ReadUnit(const JsonValue& value, std::string_view source, UnitSpec& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    reader.Number("health", out.health, 1.0, 100000.0, true);
    reader.Number("moveMeters", out.moveMeters, 0.0, 30.0, true);
    reader.Number("perception", out.perception, 0.0, 100.0, true);
    reader.Number("initiative", out.initiative, 0.0, 100.0, true);
    reader.Whole("actionPoints", out.actionPoints, 1, 10, true);
    reader.Number("armor", out.armor, 0.0, 1000.0, false);
    reader.Number("carriedShieldHealth", out.carriedShieldHealth, 0.0, 100000.0, false);
    reader.Flag("canBeHelpedUp", out.canBeHelpedUp);
    if (const JsonValue* reaction = reader.Optional("reaction", JsonValue::Type::Object, "an object"))
    {
        ObjectReader inner(*reaction, source, error);
        inner.Choice<ReactionKind>("kind", out.reaction.kind,
            {{"self", ReactionKind::Self}, {"selfProjectile", ReactionKind::SelfProjectile},
                {"selfOrAlly", ReactionKind::SelfOrAlly}});
        inner.Number("reduction", out.reaction.reduction, 0.0, 1000.0, true);
        inner.Number("range", out.reaction.range, 0.0, 60.0, out.reaction.kind == ReactionKind::SelfOrAlly);
        if (!inner.Finish())
        {
            return false;
        }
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
    return reader.Finish();
}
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
    if (const JsonValue* units = reader.Required("units", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& unit : units->items)
        {
            UnitSpec spec;
            if (!ReadUnit(unit, source, spec, error))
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
    if (!reader.Finish())
    {
        return false;
    }
    out = std::move(loaded);
    return true;
}
}
