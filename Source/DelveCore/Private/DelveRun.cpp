#include "DelveCore/DelveRun.h"

#include <algorithm>
#include <cmath>

namespace delve
{
Arena BuildRandomArena(std::uint64_t seed)
{
    constexpr double kLength = 24.0;
    constexpr double kWidth = 16.0;
    constexpr int kCoverPieces = 9;

    Arena arena;
    arena.bounds = {0.0, 0.0, kLength, kWidth};
    arena.obstacles.push_back({100, {kLength * 0.5, kWidth * 0.5, -0.1}, {kLength * 0.5, kWidth * 0.5, 0.1}});
    arena.obstacles.push_back({101, {-0.1, kWidth * 0.5, 1.5}, {0.1, kWidth * 0.5, 1.5}});
    arena.obstacles.push_back({102, {kLength + 0.1, kWidth * 0.5, 1.5}, {0.1, kWidth * 0.5, 1.5}});
    arena.obstacles.push_back({103, {kLength * 0.5, -0.1, 1.5}, {kLength * 0.5, 0.1, 1.5}});
    arena.obstacles.push_back({104, {kLength * 0.5, kWidth + 0.1, 1.5}, {kLength * 0.5, 0.1, 1.5}});

    RandomStream random(seed, StreamId::Floor);
    std::vector<Vec3> centers;
    for (int attempt = 0; attempt < 200 && static_cast<int>(centers.size()) < kCoverPieces; ++attempt)
    {
        const Vec3 center{5.0 + random.NextUnit() * (kLength - 10.0), 1.5 + random.NextUnit() * (kWidth - 3.0), 0.0};
        const double yaw = std::floor(random.NextUnit() * 4.0) * 45.0;
        const double kind = random.NextUnit();
        if (std::any_of(centers.begin(), centers.end(), [&center](const Vec3& other) { return Length(other - center) < 2.8; }))
        {
            continue;
        }
        Vec3 half{0.15, 0.9, 0.5}; // waist-high wall
        if (kind > 0.75)
        {
            half = {0.4, 0.4, 1.4}; // pillar
        }
        else if (kind > 0.5)
        {
            half = {0.6, 0.6, 0.6}; // crate
        }
        arena.obstacles.push_back({110 + static_cast<int>(centers.size()), center + Vec3{0.0, 0.0, half.z}, half, yaw});
        centers.push_back(center);
    }

    for (int i = 0; i < 8; ++i)
    {
        const double depth = i < 4 ? 2.6 : 1.2;
        const double across = kWidth * 0.5 + ((i % 4) - 1.5) * 2.2 + (i < 4 ? 0.0 : 1.1);
        arena.partySpots.push_back({depth, across, 0.0});
        arena.enemySpots.push_back({kLength - depth, across, 0.0});
    }
    return arena;
}

DelveRun StartRun(const std::vector<UnitSpec>& party, const DelveSettings& settings, const AimTuning& aim, std::uint64_t seed)
{
    DelveRun run;
    run.party = party;
    run.settings = settings;
    run.aim = aim;
    run.floors = RandomStream(seed, StreamId::Floor);
    run.loot = RandomStream(seed, StreamId::Loot);
    for (const UnitSpec& member : party)
    {
        run.members.push_back({member.health, member.spentCards});
    }
    return run;
}

RunFight NextFight(DelveRun& run)
{
    RunFight fight;
    const std::vector<std::vector<UnitSpec>>& groups = run.settings.enemyGroups;
    fight.enemyGroup =
        std::min(groups.size() - 1, static_cast<std::size_t>(run.floors.NextUnit() * static_cast<double>(groups.size())));
    std::vector<UnitSpec> enemies = groups[fight.enemyGroup];
    const double strength = run.settings.startStrength * (1.0 + run.settings.growthPerFight * run.fightsWon);
    for (UnitSpec& enemy : enemies)
    {
        enemy.health *= strength;
        for (ActionSpec& action : enemy.actions)
        {
            action.damage *= strength;
        }
    }
    const std::uint64_t high = run.floors.NextUInt32();
    fight.seed = (high << 32u) | run.floors.NextUInt32();
    std::vector<UnitSpec> party = run.party;
    for (std::size_t i = 0; i < party.size(); ++i)
    {
        party[i].spentCards = run.members[i].spentCards;
        party[i].level = LevelAfter(run.fightsWon);
    }
    fight.state = StartCombat(BuildRandomArena(fight.seed), party, enemies, run.aim, fight.seed);
    for (std::size_t i = 0; i < party.size(); ++i)
    {
        fight.state.units[i].health = run.members[i].health;
    }
    return fight;
}

int FinishFight(DelveRun& run, CombatState& state, CombatEvents& events)
{
    const int winner = WinningTeam(state);
    if (winner != kPartyTeam)
    {
        return winner;
    }
    EndCombat(state, events);
    ++run.fightsWon;
    const bool restores = run.settings.restoreEvery > 0 && run.fightsWon % run.settings.restoreEvery == 0;
    for (std::size_t i = 0; i < run.members.size(); ++i)
    {
        DelveRun::Member& member = run.members[i];
        member.health = restores ? run.party[i].health : state.units[i].health;
        member.spentCards = restores ? std::vector<int>{} : SpentCards(state.units[i]);
        if (run.settings.foundCardsBackEvery > 0 && run.fightsWon % run.settings.foundCardsBackEvery == 0)
        {
            const DeckSpec* deck = run.party[i].deck.get();
            std::erase_if(member.spentCards, [deck](int slot) { return deck->cards[static_cast<std::size_t>(slot)]->power > kStarterPower; });
        }
    }
    return winner;
}

int LevelAfter(int fightsWon) { return std::min(20, 1 + fightsWon / 2); }

std::vector<CardOffer> OfferCards(DelveRun& run, int count)
{
    std::vector<CardOffer> offers;
    if (run.settings.foundCards == nullptr || run.settings.units == nullptr)
    {
        return offers;
    }
    for (int attempt = 0; attempt < count * 50 && static_cast<int>(offers.size()) < count; ++attempt)
    {
        CardOrder order;
        order.party = &run.party;
        order.power = RollPower(run.fightsWon, run.loot);
        CardOffer offer;
        const CardSpec card = GenerateCard(*run.settings.foundCards, *run.settings.units, order, run.loot);
        std::vector<std::size_t> users;
        for (std::size_t i = 0; i < run.party.size(); ++i)
        {
            if (run.party[i].deck != nullptr && WhyNotPlayable(card, run.party[i]).empty())
            {
                users.push_back(i);
            }
        }
        if (users.empty())
        {
            continue;
        }
        offer.member = users[std::min(users.size() - 1, static_cast<std::size_t>(run.loot.NextUnit() * static_cast<double>(users.size())))];
        offer.card = std::make_shared<const CardSpec>(card);

        // It takes the place of the weakest card, and of the one with the most copies among those.
        const std::vector<std::shared_ptr<const CardSpec>>& deck = run.party[offer.member].deck->cards;
        const auto copies = [&deck](std::size_t slot) { return std::count(deck.begin(), deck.end(), deck[slot]); };
        for (std::size_t slot = 1; slot < deck.size(); ++slot)
        {
            const double weaker = deck[offer.slot]->power - deck[slot]->power;
            if (weaker > 0.0 || (weaker == 0.0 && copies(slot) > copies(offer.slot)))
            {
                offer.slot = slot;
            }
        }
        offers.push_back(std::move(offer));
    }
    return offers;
}

void TakeCard(DelveRun& run, const CardOffer& offer)
{
    UnitSpec& member = run.party[offer.member];
    DeckSpec deck = *member.deck;
    deck.cards[offer.slot] = offer.card;
    member.deck = std::make_shared<const DeckSpec>(std::move(deck));
}

int FightsUntilRestored(const DelveRun& run)
{
    return run.settings.restoreEvery > 0 ? run.settings.restoreEvery - run.fightsWon % run.settings.restoreEvery : 0;
}
}
