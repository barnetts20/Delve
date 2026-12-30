#pragma once

#include "DelveCore/AimTuning.h"
#include "DelveCore/Api.h"
#include "DelveCore/CardGenerator.h"
#include "DelveCore/Combat.h"
#include "DelveCore/RandomStream.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace delve
{
// A 24 by 16 m room with the two sides facing each other and random cover between them.
DELVECORE_API Arena BuildRandomArena(std::uint64_t seed);

struct DelveSettings
{
    std::vector<std::vector<UnitSpec>> enemyGroups; // one is picked at random for each fight
    double startStrength = 1.0;                     // multiplies enemy health and damage from the first fight
    double growthPerFight = 0.05;                   // added to enemy health and damage after every fight
    int restoreEvery = 10;                          // fights between full restorations; 0 for never
    int foundCardsBackEvery = 0; // spent found cards return after this many wins; 0 waits for the restoration
    int fightLimit = 100;
    const CardRules* foundCards = nullptr;          // when set, every win brings a choice of new cards
    const UnitCatalog* units = nullptr;             // needed for that
    int cardsPerWin = 1;                            // how many choices an automated run makes
};

// One fight after another. Wounds and spent cards carry over until the next restoration.
// The automated delves and the playable fight both use this, so they can't drift apart.
struct DelveRun
{
    struct Member
    {
        double health = 0.0;
        std::vector<int> spentCards;
    };

    std::vector<UnitSpec> party;
    DelveSettings settings;
    AimTuning aim;
    RandomStream floors{0, StreamId::Floor};
    RandomStream loot{0, StreamId::Loot};
    std::vector<Member> members;
    int fightsWon = 0;
};

struct RunFight
{
    CombatState state;
    std::uint64_t seed = 0;
    std::size_t enemyGroup = 0; // in the settings' list
};

// A found card, who could use it, and the card in that deck it would replace.
struct CardOffer
{
    std::shared_ptr<const CardSpec> card;
    std::size_t member = 0;
    std::size_t slot = 0;
};

DELVECORE_API DelveRun StartRun(const std::vector<UnitSpec>& party, const DelveSettings& settings, const AimTuning& aim, std::uint64_t seed);

DELVECORE_API RunFight NextFight(DelveRun& run);

// Call when a fight is over. After a win, spare healing is used and everything carries over. Returns the winner.
DELVECORE_API int FinishFight(DelveRun& run, CombatState& state, CombatEvents& events);

// Levels only wake card modifiers for now. One comes every two wins.
DELVECORE_API int LevelAfter(int fightsWon);

// Cards to choose from after a win, each one playable by someone in the party who has a deck.
DELVECORE_API std::vector<CardOffer> OfferCards(DelveRun& run, int count);

// Puts the card in the deck. A spent slot stays spent, so new cards are no way around attrition.
DELVECORE_API void TakeCard(DelveRun& run, const CardOffer& offer);

// How many more wins until health and cards come back. 0 when they never do.
DELVECORE_API int FightsUntilRestored(const DelveRun& run);
}
