#pragma once

#include "DelveCore/Api.h"

#include <string>
#include <string_view>

namespace delve
{
// How Perception turns into an aim cone. Loaded from Data/aim.json.
struct AimTuning
{
    double coneHalfAngleDegrees = 0.0; // at the reference Perception
    double referencePerception = 0.0;
    double changePerPoint = 0.0;       // 0.07 means each point makes the cone 7% narrower
    double minimumDegrees = 0.0;
    double maximumDegrees = 0.0;
};

// On failure, returns false and sets the error to "source:line: problem".
DELVECORE_API bool LoadAimTuning(std::string_view json, std::string_view source, AimTuning& out, std::string& error);

DELVECORE_API double ConeHalfAngleFor(const AimTuning& tuning, double perception);
}
