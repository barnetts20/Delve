#include "DelveCore/AimTuning.h"

#include "DelveCore/Json.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace delve
{
bool LoadAimTuning(std::string_view json, std::string_view source, AimTuning& out, std::string& error)
{
    JsonValue root;
    if (!ParseJson(json, source, root, error))
    {
        return false;
    }
    if (root.type != JsonValue::Type::Object)
    {
        error = ErrorAt(source, root.line, "expected an object");
        return false;
    }

    struct Field
    {
        std::string_view name;
        double AimTuning::* member;
        double minimum;
        double maximum;
    };
    static constexpr std::array<Field, 5> kFields{{
        {"coneHalfAngleDegrees", &AimTuning::coneHalfAngleDegrees, 0.0, 45.0},
        {"referencePerception", &AimTuning::referencePerception, 0.0, 100.0},
        {"changePerPoint", &AimTuning::changePerPoint, 0.0, 0.5},
        {"minimumDegrees", &AimTuning::minimumDegrees, 0.0, 45.0},
        {"maximumDegrees", &AimTuning::maximumDegrees, 0.0, 45.0},
    }};

    for (std::size_t i = 0; i < root.keys.size(); ++i)
    {
        const std::string& key = root.keys[i];
        const bool known =
            std::any_of(kFields.begin(), kFields.end(), [&key](const Field& field) { return field.name == key; });
        if (!known)
        {
            error = ErrorAt(source, root.items[i].line, "unknown field \"" + key + "\"");
            return false;
        }
    }

    AimTuning loaded;
    for (const Field& field : kFields)
    {
        const std::string name(field.name);
        const JsonValue* value = root.Find(field.name);
        if (value == nullptr)
        {
            error = ErrorAt(source, root.line, "missing field \"" + name + "\"");
            return false;
        }
        if (value->type != JsonValue::Type::Number)
        {
            error = ErrorAt(source, value->line, "\"" + name + "\" must be a number");
            return false;
        }
        if (value->number < field.minimum || value->number > field.maximum)
        {
            error = ErrorAt(source, value->line, "\"" + name + "\" is out of range");
            return false;
        }
        loaded.*field.member = value->number;
    }
    if (loaded.minimumDegrees > loaded.maximumDegrees)
    {
        error = ErrorAt(source, root.Find("minimumDegrees")->line, "\"minimumDegrees\" is larger than \"maximumDegrees\"");
        return false;
    }
    out = loaded;
    return true;
}

double ConeHalfAngleFor(const AimTuning& tuning, double perception)
{
    const double scale = std::pow(1.0 - tuning.changePerPoint, perception - tuning.referencePerception);
    return std::clamp(tuning.coneHalfAngleDegrees * scale, tuning.minimumDegrees, tuning.maximumDegrees);
}
}
