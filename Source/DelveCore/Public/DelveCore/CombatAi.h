#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Combat.h"

namespace delve
{
// Plays one whole turn for a unit. Enemies use it in the game, and automated fights use it for both sides.
DELVECORE_API void TakeAiTurn(CombatState& state, int unitId, RandomStream& previewRandom, CombatEvents& events);
}
