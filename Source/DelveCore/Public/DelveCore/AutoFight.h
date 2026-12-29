#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Combat.h"

#include <cstdint>
#include <string>
#include <vector>

namespace delve
{
struct UnitReport
{
    std::string unit;
    int team = kPartyTeam;
    double healthShare = 0.0; // health left at the end, from 0 to 1
    double damageDealt = 0.0; // to enemies only; a construct's damage counts for its summoner
    double damageTaken = 0.0;
    double damagePrevented = 0.0; // by this unit's reactions
    double healingDone = 0.0;
    int timesDowned = 0;
};

struct FightReport
{
    int winner = kNoTeam; // kNoTeam when the round limit was reached
    int rounds = 0;
    int partyTurns = 0;
    int partyMoves = 0;
    int partyActions = 0;
    int projectiles = 0;
    int projectileHits = 0;     // on the other team
    int projectileAllyHits = 0; // on the shooter's own team
    std::vector<UnitReport> units;
};

inline constexpr int kFightRoundLimit = 40;

// A 24 by 16 m room with the two sides facing each other and random cover between them.
DELVECORE_API Arena BuildRandomArena(std::uint64_t seed);

// Plays a whole fight with the AI on both sides.
DELVECORE_API FightReport RunAutoFight(const Arena& arena, const std::vector<UnitSpec>& party,
    const std::vector<UnitSpec>& enemies, const AimTuning& aim, std::uint64_t seed, CombatEvents* log = nullptr);

// One fight after another, carrying wounds along, until the party loses.
struct DelveSettings
{
    std::vector<std::vector<UnitSpec>> enemyGroups; // one is picked at random for each fight
    double startStrength = 1.0;                     // multiplies enemy health and damage from the first fight
    double growthPerFight = 0.05;                   // added to enemy health and damage after every fight
    int restoreEvery = 6;                           // fights between full restorations; 0 for never
    int fightLimit = 100;
};

struct DelveReport
{
    int fightsWon = 0;
    int rounds = 0;
    std::vector<UnitReport> party; // totals for the whole delve
};

DELVECORE_API DelveReport RunAutoDelve(const std::vector<UnitSpec>& party, const DelveSettings& settings, const AimTuning& aim,
    std::uint64_t seed);
}
