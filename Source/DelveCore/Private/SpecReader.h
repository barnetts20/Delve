#pragma once

#include "DelveCore/Cards.h"
#include "DelveCore/Json.h"
#include "DelveCore/Units.h"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace delve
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

inline constexpr std::initializer_list<std::pair<std::string_view, DamageType>> kDamageTypes{
    {"plain", DamageType::Plain}, {"slash", DamageType::Slash}, {"pierce", DamageType::Pierce}, {"blunt", DamageType::Blunt},
    {"heat", DamageType::Heat}, {"cold", DamageType::Cold}, {"electric", DamageType::Electric}, {"caustic", DamageType::Caustic},
    {"poison", DamageType::Poison}, {"psychic", DamageType::Psychic}, {"holy", DamageType::Holy}};

inline constexpr std::initializer_list<std::pair<std::string_view, Stat>> kStats{{"strength", Stat::Strength}, {"agility", Stat::Agility},
    {"perception", Stat::Perception}, {"toughness", Stat::Toughness}, {"intellect", Stat::Intellect}, {"presence", Stat::Presence}};

inline constexpr std::initializer_list<std::pair<std::string_view, ActionKind>> kActionKinds{{"projectile", ActionKind::Projectile}, {"melee", ActionKind::Melee}, {"shield", ActionKind::Shield},
        {"mark", ActionKind::Mark}, {"raiseWall", ActionKind::RaiseWall}, {"hazard", ActionKind::Hazard},
        {"helpUp", ActionKind::HelpUp}, {"challenge", ActionKind::Challenge},
        {"mind", ActionKind::Mind}, {"blast", ActionKind::Blast}, {"shove", ActionKind::Shove}, {"heal", ActionKind::Heal},
        {"empower", ActionKind::Empower}, {"rush", ActionKind::Rush}, {"hide", ActionKind::Hide},
        {"suppress", ActionKind::Suppress}, {"sanctuary", ActionKind::Sanctuary}, {"catalyze", ActionKind::Catalyze},
        {"summon", ActionKind::Summon}, {"analyze", ActionKind::Analyze}};

// Scales, then adds to, one of an action's numbers. Returns false for an unknown name.
bool ChangeAction(ActionSpec& action, std::string_view field, double scale, double add);

void ReadNames(ObjectReader& reader, std::string_view name, std::vector<std::string>& out, bool canRepeat = false);

// The needs of a card or one of its parts, and the changes a part makes. In Cards.cpp.
bool ReadNeeds(ObjectReader& owner, std::string_view source, const UnitCatalog& units, bool canNeedStats, std::vector<Requirement>& out,
    std::string& error);

bool ReadAction(const JsonValue& value, std::string_view source, ActionSpec& out, std::string& error, bool isNamed = true);
}
