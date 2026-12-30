#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/AutoFight.h"
#include "DelveCore/CardBench.h"
#include "DelveCore/CardGenerator.h"
#include "DelveCore/Cards.h"
#include "DelveCore/Milestones.h"
#include "DelveCore/PlayerTurn.h"
#include "DelveCore/SelfTest.h"
#include "DelveCore/TestRoom.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
int RunTests()
{
    int failed = 0;
    for (const delve::SelfTestResult& result : delve::RunSelfTests())
    {
        std::printf("%s  %s\n", result.failures.empty() ? "pass" : "FAIL", result.name.c_str());
        for (const std::string& failure : result.failures)
        {
            std::printf("        %s\n", failure.c_str());
        }
        failed += result.failures.empty() ? 0 : 1;
    }
    std::printf("%s\n", failed == 0 ? "All tests passed." : "Some tests failed.");
    return failed == 0 ? 0 : 1;
}

bool ReadDataFile(const std::string& name, std::string& contents)
{
    const std::string path = std::string(DELVE_DATA_DIR) + "/" + name;
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "Can't open %s\n", path.c_str());
        return false;
    }
    std::ostringstream stream;
    stream << file.rdbuf();
    contents = stream.str();
    return true;
}

bool LoadTuning(delve::AimTuning& tuning)
{
    std::string contents;
    std::string error;
    if (!ReadDataFile("aim.json", contents))
    {
        return false;
    }
    if (!delve::LoadAimTuning(contents, "Data/aim.json", tuning, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
}

struct TestFight
{
    delve::AimTuning aim;
    std::vector<delve::UnitSpec> party;
    std::vector<delve::UnitSpec> enemies;
    delve::UnitCatalog catalog;
};

// Turns "a,b,c" into units. An empty list gives the fallback.
bool PickUnits(const delve::UnitCatalog& catalog, const std::string& list, const std::vector<std::string>& fallback,
    std::vector<delve::UnitSpec>& out)
{
    std::vector<std::string> ids = fallback;
    if (!list.empty())
    {
        ids.clear();
        std::istringstream stream(list);
        for (std::string id; std::getline(stream, id, ',');)
        {
            ids.push_back(id);
        }
    }
    for (const std::string& id : ids)
    {
        const delve::UnitSpec* unit = catalog.Find(id);
        if (unit == nullptr)
        {
            std::fprintf(stderr, "Unknown unit \"%s\"\n", id.c_str());
            return false;
        }
        out.push_back(*unit);
    }
    return true;
}

bool LoadTestFight(TestFight& fight, const std::string& partyList = "", const std::string& enemyList = "")
{
    std::string contents;
    std::string error;
    delve::UnitCatalog& catalog = fight.catalog;
    if (!LoadTuning(fight.aim) || !ReadDataFile("units.json", contents))
    {
        return false;
    }
    if (!delve::LoadUnitCatalog(contents, "Data/units.json", catalog, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return PickUnits(catalog, partyList, catalog.testParty, fight.party) &&
        PickUnits(catalog, enemyList, catalog.testEnemies, fight.enemies);
}

bool LoadAllCards(const delve::UnitCatalog& units, delve::CardCatalog& out)
{
    std::string contents;
    std::string error;
    if (!ReadDataFile("cards.json", contents))
    {
        return false;
    }
    if (!delve::LoadCards(contents, "Data/cards.json", units, out, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
}

// Plays one fight and prints every event, for reading along.
int RunOneFight(std::uint64_t seed, const std::string& partyList, const std::string& enemyList, bool withCards)
{
    TestFight fight;
    delve::CardCatalog cards;
    if (!LoadTestFight(fight, partyList, enemyList) || (withCards && !LoadAllCards(fight.catalog, cards)))
    {
        return 1;
    }
    for (delve::UnitSpec& member : fight.party)
    {
        delve::GiveStarterDeck(member, cards);
    }
    delve::CombatEvents log;
    const delve::FightReport report =
        delve::RunAutoFight(delve::BuildRandomArena(seed), fight.party, fight.enemies, fight.aim, seed, &log);
    const auto name = [&report](int id)
    {
        if (id <= 0 || id >= 100)
        {
            return std::string("cover");
        }
        const bool isMember = id <= static_cast<int>(report.units.size());
        return (isMember ? report.units[static_cast<std::size_t>(id - 1)].unit : std::string("construct")) + "#" + std::to_string(id);
    };
    // Cards are added as the fight goes on, so only the ones from the kit have a name by now.
    const auto actionName = [&fight](const delve::CombatEvent& e)
    {
        const std::size_t partySize = fight.party.size();
        const std::size_t unit = static_cast<std::size_t>(e.sourceId - 1);
        const std::size_t action = static_cast<std::size_t>(e.amount);
        const std::vector<delve::UnitSpec>& team = unit < partySize ? fight.party : fight.enemies;
        const std::size_t place = unit < partySize ? unit : unit - partySize;
        return place < team.size() && action < team[place].actions.size() ? team[place].actions[action].id : std::string("a card");
    };
    for (const delve::CombatEvent& e : log)
    {
        const std::string source = name(e.sourceId);
        const std::string target = name(e.targetId);
        switch (e.type)
        {
        case delve::CombatEventType::RoundStarted: std::printf("\nRound %.0f\n", e.amount); break;
        case delve::CombatEventType::TurnStarted: std::printf(" %s\n", source.c_str()); break;
        case delve::CombatEventType::Moved: std::printf("   moves %.1f m to (%.1f, %.1f)\n", e.amount, e.to.x, e.to.y); break;
        case delve::CombatEventType::ActionUsed: std::printf("   uses %s\n", actionName(e).c_str()); break;
        case delve::CombatEventType::CardDrawn: std::printf("   draws a card\n"); break;
        case delve::CombatEventType::CreatureHit: std::printf("   hits %s\n", target.c_str()); break;
        case delve::CombatEventType::ObstacleHit: std::printf("   hits cover\n"); break;
        case delve::CombatEventType::ShotMissed: std::printf("   misses\n"); break;
        case delve::CombatEventType::Reacted:
            if (e.amount > 0.0)
            {
                std::printf("     %s reacts: -%.0f\n", source.c_str(), e.amount);
            }
            else
            {
                std::printf("     %s strikes at %s as it leaves\n", source.c_str(), target.c_str());
            }
            break;
        case delve::CombatEventType::Damaged: std::printf("     %s loses %.1f\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::Pushed: std::printf("     %s is pushed %.1f m%s\n", target.c_str(), delve::Length(e.to - e.from), e.amount > 0.0 ? " into something" : ""); break;
        case delve::CombatEventType::Downed: std::printf("     %s is down\n", target.c_str()); break;
        case delve::CombatEventType::Died: std::printf("     %s dies\n", target.c_str()); break;
        case delve::CombatEventType::HelpedUp: std::printf("   helps %s up\n", target.c_str()); break;
        case delve::CombatEventType::Shielded: std::printf("   shields %s for %.0f\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::Marked: std::printf("   marks %s\n", target.c_str()); break;
        case delve::CombatEventType::Challenged: std::printf("   challenges %s\n", target.c_str()); break;
        case delve::CombatEventType::CarriedShieldHit: std::printf("     %s's shield takes %.1f\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::CarriedShieldBroken: std::printf("     %s's shield breaks\n", target.c_str()); break;
        case delve::CombatEventType::WallRaised: std::printf("   raises a wall\n"); break;
        case delve::CombatEventType::HazardPlaced: std::printf("   burns the ground at (%.1f, %.1f)\n", e.to.x, e.to.y); break;
        case delve::CombatEventType::Analyzed: std::printf("   analyzes %s\n", target.c_str()); break;
        case delve::CombatEventType::Exploded: std::printf("   explosion at (%.1f, %.1f)\n", e.to.x, e.to.y); break;
        case delve::CombatEventType::Healed: std::printf("   heals %s for %.0f\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::Empowered: std::printf("   empowers %s by %.0f\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::Rushed: std::printf("   rushes\n"); break;
        case delve::CombatEventType::Hidden: std::printf("   hides\n"); break;
        case delve::CombatEventType::Revealed: std::printf("     %s is revealed\n", target.c_str()); break;
        case delve::CombatEventType::Hindered: std::printf("   hinders %s\n", target.c_str()); break;
        case delve::CombatEventType::Lingering: std::printf("     %s will lose %.0f more each turn\n", target.c_str(), e.amount); break;
        case delve::CombatEventType::SanctuaryPlaced: std::printf("   creates a sanctuary\n"); break;
        case delve::CombatEventType::Summoned: std::printf("   summons %s\n", target.c_str()); break;
        default: break;
        }
    }
    std::printf("\n%s after %d rounds\n",
        report.winner == delve::kPartyTeam ? "The party wins" : report.winner == delve::kEnemyTeam ? "The enemies win" : "Nobody wins",
        report.rounds);
    return 0;
}

// Plays many fights in different rooms and prints averages.
int RunManyFights(int count, const std::string& partyList, const std::string& enemyList)
{
    TestFight fight;
    if (count < 1 || !LoadTestFight(fight, partyList, enemyList))
    {
        return 1;
    }
    int wins = 0;
    int stalemates = 0;
    int losses = 0;
    int fightsWithDowned = 0;
    std::vector<int> roundCounts(static_cast<std::size_t>(delve::kFightRoundLimit) + 1, 0);
    double rounds = 0, turns = 0, moves = 0, actions = 0, shots = 0, hits = 0, allyHits = 0, healthLeft = 0;
    std::vector<delve::UnitReport> totals;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < count; ++i)
    {
        const std::uint64_t seed = static_cast<std::uint64_t>(i) + 1;
        const delve::FightReport report =
            delve::RunAutoFight(delve::BuildRandomArena(seed), fight.party, fight.enemies, fight.aim, seed);
        wins += report.winner == delve::kPartyTeam ? 1 : 0;
        losses += report.winner == delve::kEnemyTeam ? 1 : 0;
        stalemates += report.winner == delve::kNoTeam ? 1 : 0;
        ++roundCounts[static_cast<std::size_t>(report.rounds)];
        rounds += report.rounds;
        turns += report.partyTurns;
        moves += report.partyMoves;
        actions += report.partyActions;
        shots += report.projectiles;
        hits += report.projectileHits;
        allyHits += report.projectileAllyHits;
        totals.resize(report.units.size());
        bool anyDowned = false;
        for (std::size_t u = 0; u < report.units.size(); ++u)
        {
            const delve::UnitReport& unit = report.units[u];
            totals[u].unit = unit.unit;
            totals[u].team = unit.team;
            totals[u].healthShare += unit.healthShare;
            totals[u].damageDealt += unit.damageDealt;
            totals[u].damageTaken += unit.damageTaken;
            totals[u].damagePrevented += unit.damagePrevented;
            totals[u].healingDone += unit.healingDone;
            totals[u].timesDowned += unit.timesDowned;
            if (unit.team == delve::kPartyTeam)
            {
                healthLeft += unit.healthShare / static_cast<double>(fight.party.size());
                anyDowned = anyDowned || unit.timesDowned > 0;
            }
        }
        fightsWithDowned += anyDowned ? 1 : 0;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const double n = count;

    std::printf("%d fights, %.1f ms each\n\n", count, seconds * 1000.0 / n);
    std::printf("Party wins           %.1f%% (losses %.1f%%, unfinished %.1f%%)\n", 100 * wins / n, 100 * losses / n, 100 * stalemates / n);
    std::printf("Party health left    %.0f%%\n", 100 * healthLeft / n);
    std::printf("Someone went down    %.0f%% of fights\n", 100 * fightsWithDowned / n);
    std::printf("Rounds               %.1f on average\n", rounds / n);
    std::printf("Party per round      %.1f turns, %.1f moves, %.1f action points spent\n", turns / rounds, moves / rounds, actions / rounds);
    std::printf("Shots that hit       %.0f%%, and %.1f%% hit an ally\n\n", 100 * hits / shots, 100 * allyHits / shots);
    std::printf("Rounds  Fights\n");
    for (std::size_t r = 0; r < roundCounts.size(); ++r)
    {
        if (roundCounts[r] > 0)
        {
            std::printf("%6zu  %5.1f%%\n", r, 100 * roundCounts[r] / n);
        }
    }
    std::printf("\n%-14s %8s %8s %10s %8s %8s %12s\n", "Unit", "dealt", "taken", "prevented", "healed", "downed", "health left");
    for (const delve::UnitReport& unit : totals)
    {
        std::printf("%-14s %8.1f %8.1f %10.1f %8.1f %8.2f %11.0f%%\n", unit.unit.c_str(), unit.damageDealt / n, unit.damageTaken / n,
            unit.damagePrevented / n, unit.healingDone / n, unit.timesDowned / n, 100 * unit.healthShare / n);
    }
    return 0;
}

struct DelveSummary
{
    double averageWon = 0.0;
    int medianWon = 0;
    int bestWon = 0;
    double roundsPerFight = 0.0;
    double cardsPerFight = 0.0;
    std::vector<delve::UnitReport> party; // averages per fight
};

// Splits the delves over the processor's cores. The results don't depend on how many there are.
DelveSummary RunManyDelves(int count, const TestFight& fight, const delve::DelveSettings& settings)
{
    std::vector<delve::DelveReport> reports(static_cast<std::size_t>(count));
    std::atomic<int> next{0};
    const auto work = [&]
    {
        for (int i = next++; i < count; i = next++)
        {
            reports[static_cast<std::size_t>(i)] =
                delve::RunAutoDelve(fight.party, settings, fight.aim, static_cast<std::uint64_t>(i) + 1);
        }
    };
    std::vector<std::thread> threads;
    for (unsigned int i = 1; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
    {
        threads.emplace_back(work);
    }
    work();
    for (std::thread& thread : threads)
    {
        thread.join();
    }

    DelveSummary summary;
    std::vector<int> won;
    double fights = 0.0;
    double rounds = 0.0;
    summary.party.resize(fight.party.size());
    for (const delve::DelveReport& report : reports)
    {
        won.push_back(report.fightsWon);
        fights += report.fightsWon + (report.fightsWon < settings.fightLimit ? 1 : 0); // the last one was lost
        rounds += report.rounds;
        summary.cardsPerFight += report.cardsPlayed;
        summary.averageWon += static_cast<double>(report.fightsWon) / count;
        for (std::size_t u = 0; u < report.party.size(); ++u)
        {
            summary.party[u].unit = report.party[u].unit;
            summary.party[u].damageDealt += report.party[u].damageDealt;
            summary.party[u].damageTaken += report.party[u].damageTaken;
            summary.party[u].damagePrevented += report.party[u].damagePrevented;
            summary.party[u].healingDone += report.party[u].healingDone;
            summary.party[u].timesDowned += report.party[u].timesDowned;
        }
    }
    std::sort(won.begin(), won.end());
    summary.medianWon = won[won.size() / 2];
    summary.bestWon = won.back();
    summary.roundsPerFight = rounds / fights;
    summary.cardsPerFight /= fights;
    for (delve::UnitReport& unit : summary.party)
    {
        unit.damageDealt /= fights;
        unit.damageTaken /= fights;
        unit.damagePrevented /= fights;
        unit.healingDone /= fights;
    }
    return summary;
}

// Small groups are three stronger enemies instead of five.
bool LoadDelve(const std::string& partyList, TestFight& fight, delve::DelveSettings& settings, bool smallGroups = false)
{
    if (!LoadTestFight(fight, partyList))
    {
        return false;
    }
    settings.startStrength = smallGroups ? 1.35 : 1.0;
    if (const char* back = std::getenv("DELVE_FOUND_BACK_EVERY"))
    {
        settings.foundCardsBackEvery = std::atoi(back);
    }
    if (const char* restoreEvery = std::getenv("DELVE_RESTORE_EVERY")) // to compare spacings without rebuilding
    {
        settings.restoreEvery = std::atoi(restoreEvery);
    }
    for (const delve::EnemyGroup& group : fight.catalog.enemyGroups)
    {
        std::vector<delve::UnitSpec>& enemies = settings.enemyGroups.emplace_back();
        for (std::size_t i = 0; i < group.units.size(); ++i)
        {
            // The first and the last two are a fair sample of a mixed group.
            if (!smallGroups || i == 0 || i + 2 >= group.units.size())
            {
                enemies.push_back(*fight.catalog.Find(group.units[i]));
            }
        }
    }
    return !settings.enemyGroups.empty();
}

bool LoadGenerator(const delve::UnitCatalog& units, delve::CardRules& out)
{
    std::string contents;
    std::string error;
    if (!ReadDataFile("card-generator.json", contents))
    {
        return false;
    }
    if (!delve::LoadCardRules(contents, "Data/card-generator.json", units, out, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
}

// Every subclass that could play this card with the gear it starts with.
std::vector<std::string> PlayersOf(const delve::CardSpec& card, const delve::UnitCatalog& units)
{
    std::vector<std::string> players;
    for (const delve::UnitSpec& unit : units.units)
    {
        if (!unit.classId.empty() && delve::WhyNotPlayable(card, unit).empty())
        {
            players.push_back(unit.id);
        }
    }
    return players;
}

// Whole decks of generated cards, for comparing with the starter decks.
void GiveGeneratedDeck(delve::UnitSpec& unit, const delve::CardRules& rules, const delve::UnitCatalog& units, double power, delve::RandomStream& random)
{
    delve::DeckSpec deck;
    deck.unit = unit.id;
    const std::vector<delve::UnitSpec> only{unit};
    delve::CardOrder order;
    order.power = power;
    order.party = &only;
    while (deck.cards.size() < static_cast<std::size_t>(delve::kDeckSize))
    {
        const delve::CardSpec card = delve::GenerateCard(rules, units, order, random);
        if (delve::WhyNotPlayable(card, unit).empty())
        {
            deck.cards.push_back(std::make_shared<const delve::CardSpec>(card));
        }
    }
    unit.deck = std::make_shared<const delve::DeckSpec>(std::move(deck));
}

// Generates many cards and checks each one against the rules every card has to follow.
int CheckGenerator(int count)
{
    TestFight fight;
    delve::CardRules rules;
    if (count < 1 || !LoadTestFight(fight) || !LoadGenerator(fight.catalog, rules))
    {
        return 1;
    }
    std::map<std::string, int> problems;
    std::map<std::string, int> names;
    std::map<std::string, int> players;
    std::map<std::size_t, int> partCounts;
    const auto start = std::chrono::steady_clock::now();
    delve::RandomStream random(1, delve::StreamId::Loot);
    for (int i = 0; i < count; ++i)
    {
        delve::CardOrder order;
        order.power = delve::kStarterPower + std::floor(66.0 * random.NextUnit());
        delve::CardReceipt receipt;
        const delve::CardSpec card = delve::GenerateCard(rules, fight.catalog, order, random, &receipt);
        for (const std::string& problem : delve::CheckCard(card, receipt, fight.catalog))
        {
            if (problems[problem]++ == 0)
            {
                std::printf("%s: %s\n  %s\n", card.id.c_str(), problem.c_str(), delve::WriteCard(card).c_str());
            }
        }
        ++names[card.id];
        ++partCounts[card.parts.size()];
        for (const std::string& player : PlayersOf(card, fight.catalog))
        {
            ++players[player];
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%d cards in %.1f s, with %d different names\n", count, seconds, static_cast<int>(names.size()));
    int bad = 0;
    for (const auto& [problem, times] : problems)
    {
        std::printf("  %6d  %s\n", times, problem.c_str());
        bad += times;
    }
    std::printf("%s\n\nShare of all cards each subclass can play with its starting gear\n", bad == 0 ? "Every card follows the rules." : "Some cards break the rules.");
    for (const auto& [player, times] : players)
    {
        std::printf("  %-14s %3.0f%%\n", player.c_str(), 100.0 * times / count);
    }
    return bad == 0 ? 0 : 1;
}

// Prints generated cards the way a player would read them.
int PrintGenerated(int count, double power, std::uint64_t seed)
{
    TestFight fight;
    delve::CardRules rules;
    if (count < 1 || !LoadTestFight(fight) || !LoadGenerator(fight.catalog, rules))
    {
        return 1;
    }
    delve::RandomStream random(seed, delve::StreamId::Loot);
    for (int i = 0; i < count; ++i)
    {
        delve::CardOrder order;
        order.power = power > 0.0 ? power : delve::kStarterPower + std::floor(66.0 * random.NextUnit());
        delve::CardReceipt receipt;
        const delve::CardSpec card = delve::GenerateCard(rules, fight.catalog, order, random, &receipt);
        const std::vector<std::string> players = PlayersOf(card, fight.catalog);
        delve::UnitSpec reader = players.empty() ? fight.party.front() : *fight.catalog.Find(players.front());
        std::printf("%s   (power %.0f, %d action point%s)\n", delve::DisplayName(card.id).c_str(), card.power, card.cost, card.cost == 1 ? "" : "s");
        for (const std::string& line : delve::DescribeCard(card, reader))
        {
            std::printf("    %s\n", line.c_str());
        }
        std::printf("\n");
    }
    return 0;
}

// How deep one party gets when fights keep coming.
int RunDelves(int count, const std::string& partyList, bool withCards, double generatedPower)
{
    TestFight fight;
    delve::DelveSettings settings;
    if (count < 1 || !LoadDelve(partyList, fight, settings))
    {
        return 1;
    }
    delve::CardCatalog cards;
    if (withCards && !LoadAllCards(fight.catalog, cards))
    {
        return 1;
    }
    for (delve::UnitSpec& member : fight.party)
    {
        delve::GiveStarterDeck(member, cards);
    }
    delve::CardRules rules;
    const char* found = std::getenv("DELVE_CARDS_PER_WIN"); // lets the party pick up generated cards along the way
    if ((generatedPower > 0.0 || found != nullptr) && !LoadGenerator(fight.catalog, rules))
    {
        return 1;
    }
    if (found != nullptr)
    {
        settings.foundCards = &rules;
        settings.units = &fight.catalog;
        settings.cardsPerWin = std::atoi(found);
    }
    delve::RandomStream random(1, delve::StreamId::Loot);
    for (delve::UnitSpec& member : fight.party)
    {
        if (generatedPower > 0.0)
        {
            GiveGeneratedDeck(member, rules, fight.catalog, generatedPower, random);
        }
    }
    const DelveSummary summary = RunManyDelves(count, fight, settings);
    std::printf("Fights won   average %.1f, median %d, best %d\n", summary.averageWon, summary.medianWon, summary.bestWon);
    std::printf("Cards        %.1f played per fight\n", summary.cardsPerFight);
    std::printf("Rounds       %.1f per fight\n\n%-14s %8s %8s %10s %8s\n", summary.roundsPerFight, "Per fight", "dealt", "taken", "prevented", "healed");
    for (const delve::UnitReport& unit : summary.party)
    {
        std::printf("%-14s %8.1f %8.1f %10.1f %8.1f\n", unit.unit.c_str(), unit.damageDealt, unit.damageTaken, unit.damagePrevented, unit.healingDone);
    }
    return 0;
}

// Tries every subclass in the slot it is meant for, with the rest of the party unchanged.
int RunRoster(int count, bool withCards)
{
    const std::vector<std::pair<std::string, std::vector<std::string>>> slots{
        {"defender", {"defender", "commander", "paladin"}},
        {"doctor", {"doctor", "apostle"}},
        {"specialist", {"specialist", "berserker", "skulker", "sniper", "esper", "illusionist", "tinkerer", "biochemist", "crusader"}},
        {"elementalist", {"elementalist"}},
    };
    const std::vector<std::string> usual{"defender", "specialist", "elementalist", "doctor"};
    std::printf("%-14s %-14s %10s %8s %8s %8s %10s %8s\n", "Subclass", "instead of", "fights won", "rounds", "dealt", "taken", "prevented", "healed");
    for (const auto& [slot, subclasses] : slots)
    {
        for (const std::string& subclass : subclasses)
        {
            std::string party;
            std::size_t position = 0;
            for (std::size_t i = 0; i < usual.size(); ++i)
            {
                position = usual[i] == slot ? i : position;
                party += (i > 0 ? "," : "") + (usual[i] == slot ? subclass : usual[i]);
            }
            TestFight fight;
            delve::DelveSettings settings;
            delve::CardCatalog cards;
            if (count < 1 || !LoadDelve(party, fight, settings) || (withCards && !LoadAllCards(fight.catalog, cards)))
            {
                return 1;
            }
            for (delve::UnitSpec& member : fight.party)
            {
                delve::GiveStarterDeck(member, cards);
            }
            const DelveSummary summary = RunManyDelves(count, fight, settings);
            const delve::UnitReport& unit = summary.party[position];
            std::printf("%-14s %-14s %10.1f %8.1f %8.1f %8.1f %10.1f %8.1f\n", subclass.c_str(), slot.c_str(), summary.averageWon,
                summary.roundsPerFight, unit.damageDealt, unit.damageTaken, unit.damagePrevented, unit.healingDone);
            std::fflush(stdout);
        }
    }
    return 0;
}

// What each card adds, from delves in which one party member has a deck of nothing else.
int RunCards(int count, const std::string& only)
{
    TestFight fight;
    delve::DelveSettings settings;
    delve::CardCatalog cards;
    if (count < 1 || !LoadDelve("", fight, settings) || !LoadAllCards(fight.catalog, cards))
    {
        return 1;
    }
    const DelveSummary without = RunManyDelves(count, fight, settings);
    std::printf("Without cards the party wins %.1f fights.\n\n%-14s %-18s %8s %8s\n", without.averageWon, "Deck", "Card", "gain", "played");
    for (delve::UnitSpec& member : fight.party)
    {
        const std::shared_ptr<const delve::DeckSpec> deck = cards.FindDeck(member.id);
        for (std::size_t i = 0; deck != nullptr && i < deck->cards.size(); ++i)
        {
            if ((i > 0 && deck->cards[i] == deck->cards[i - 1]) || (!only.empty() && only.find(deck->cards[i]->id) == std::string::npos))
            {
                continue; // copies are next to each other
            }
            delve::DeckSpec single;
            single.unit = member.id;
            single.cards.assign(static_cast<std::size_t>(delve::kDeckSize), deck->cards[i]);
            member.deck = std::make_shared<const delve::DeckSpec>(std::move(single));
            const DelveSummary summary = RunManyDelves(count, fight, settings);
            std::printf("%-14s %-18s %+8.1f %8.1f\n", member.id.c_str(), deck->cards[i]->id.c_str(), summary.averageWon - without.averageWon,
                summary.cardsPerFight);
            std::fflush(stdout);
        }
        member.deck = nullptr;
    }
    return 0;
}

// Measures the starter decks' cards, and lists what they are worth.
int RunCardWorth(int situations)
{
    TestFight fight;
    delve::CardCatalog cards;
    if (!LoadTestFight(fight) || !LoadAllCards(fight.catalog, cards))
    {
        return 1;
    }
    delve::CardBench bench(fight.catalog, fight.aim, situations, 1);
    std::printf("%-14s %-20s %6s %8s\n", "Deck", "Card", "cost", "per AP");
    for (const auto& deck : cards.decks)
    {
        for (std::size_t i = 0; i < deck->cards.size(); ++i)
        {
            const delve::CardSpec& card = *deck->cards[i];
            if ((i == 0 || deck->cards[i] != deck->cards[i - 1]) && delve::CardBench::CanMeasure(card))
            {
                std::printf("%-14s %-20s %6d %8.1f\n", deck->unit.c_str(), card.id.c_str(), card.cost, bench.Measure(card, deck->unit) / std::max(1, card.cost));
                std::fflush(stdout);
            }
        }
    }
    return 0;
}

std::string Quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char c : text)
    {
        out += c == '"' || c == '\\' ? std::string("\\") + c : std::string(1, c);
    }
    return out + "\"";
}

std::string QuotedList(const std::vector<std::string>& texts)
{
    std::string out = "[";
    for (std::size_t i = 0; i < texts.size(); ++i)
    {
        out += (i > 0 ? "," : "") + Quoted(texts[i]);
    }
    return out + "]";
}

// What a card asks for, and its parts, for the review page.
std::string CardFacts(const delve::CardSpec& card)
{
    const delve::UnitSpec nobody;
    std::vector<std::string> needs;
    for (const delve::Requirement& need : card.needs)
    {
        needs.push_back(delve::WhyNotMet(need, nobody));
    }
    std::string out = "\"cost\":" + std::to_string(card.cost) + ",\"power\":" + std::to_string(static_cast<int>(card.power)) + ",\"needs\":" + QuotedList(needs) + ",\"parts\":[";
    for (std::size_t i = 0; i < card.parts.size(); ++i)
    {
        const delve::CardPart& part = card.parts[i];
        std::vector<std::string> partNeeds;
        for (const delve::Requirement& need : part.needs)
        {
            partNeeds.push_back(delve::WhyNotMet(need, nobody));
        }
        out += (i > 0 ? ",{" : "{") + std::string("\"text\":") + Quoted(part.text) + ",\"level\":" + std::to_string(part.wakesAt) + ",\"needs\":" + QuotedList(partNeeds) + "}";
    }
    return out + "]";
}

// Every starter deck and a spread of generated cards as JSON, with what the bench says each is worth.
int WriteReviewData(const std::string& path, int situations, int generated)
{
    TestFight fight;
    delve::CardCatalog cards;
    delve::CardRules rules;
    if (!LoadTestFight(fight) || !LoadAllCards(fight.catalog, cards) || !LoadGenerator(fight.catalog, rules))
    {
        return 1;
    }
    delve::CardBench bench(fight.catalog, fight.aim, situations, 1);
    const auto worth = [&bench](const delve::CardSpec& card, const std::string& unit)
    {
        char text[32] = "null";
        if (delve::CardBench::CanMeasure(card))
        {
            std::snprintf(text, sizeof(text), "%.1f", bench.Measure(card, unit) / std::max(1, card.cost));
        }
        return std::string(text);
    };
    std::ofstream out(path);
    out << "{\"decks\":[";
    for (std::size_t d = 0; d < cards.decks.size(); ++d)
    {
        const delve::DeckSpec& deck = *cards.decks[d];
        const delve::UnitSpec unit = *fight.catalog.Find(deck.unit);
        out << (d > 0 ? ",\n" : "\n") << "{\"unit\":" << Quoted(deck.unit) << ",\"cards\":[";
        for (std::size_t i = 0; i < deck.cards.size();)
        {
            const delve::CardSpec& card = *deck.cards[i];
            std::size_t copies = 0;
            for (; i + copies < deck.cards.size() && deck.cards[i + copies] == deck.cards[i]; ++copies)
            {
            }
            std::vector<std::string> asleep;
            for (const delve::CardPart& part : card.parts)
            {
                asleep.push_back(delve::WhyAsleep(part, unit));
            }
            out << (i > 0 ? ",\n" : "\n") << "{\"id\":" << Quoted(card.id) << ",\"name\":" << Quoted(delve::DisplayName(card.id)) << ",\"copies\":" << copies << ","
                << CardFacts(card) << ",\"asleep\":" << QuotedList(asleep) << ",\"does\":" << Quoted(delve::DescribeAction(delve::MakeCardAction(card, unit)))
                << ",\"worth\":" << worth(card, deck.unit) << "}";
            i += copies;
        }
        out << "]}";
    }
    out << "],\"found\":[";
    delve::RandomStream random(7, delve::StreamId::Loot);
    for (int written = 0; written < generated;)
    {
        delve::CardOrder order;
        order.power = 35.0 + 13.75 * (written % 5);
        delve::CardReceipt receipt;
        const delve::CardSpec card = delve::GenerateCard(rules, fight.catalog, order, random, &receipt);
        const std::vector<std::string> players = PlayersOf(card, fight.catalog);
        if (players.empty())
        {
            continue;
        }
        delve::UnitSpec unit = *fight.catalog.Find(players[static_cast<std::size_t>(random.NextUnit() * static_cast<double>(players.size()))]);
        out << (written > 0 ? ",\n" : "\n") << "{\"id\":" << Quoted("found" + std::to_string(written + 1)) << ",\"name\":" << Quoted(delve::DisplayName(card.id))
            << ",\"base\":" << Quoted(receipt.base) << ",\"players\":" << QuotedList(players) << "," << CardFacts(card) << ",\"unit\":" << Quoted(unit.id) << ",\"does\":[";
        bool first = true;
        for (const int level : {1, 3, 5, 7, 10, 13, 16, 19})
        {
            unit.level = level;
            out << (first ? "" : ",") << Quoted(delve::DescribeAction(delve::MakeCardAction(card, unit)));
            first = false;
        }
        out << "],\"worth\":" << worth(card, unit.id) << "}";
        ++written;
    }
    out << "]}\n";
    std::printf("Wrote %s\n", path.c_str());
    return 0;
}

// Measures many generated cards and shows where the prices are off: 1 means a part gives exactly what it costs.
int RunGeneratorReport(int count, int situations, double power)
{
    TestFight fight;
    delve::CardRules rules;
    if (count < 1 || !LoadTestFight(fight) || !LoadGenerator(fight.catalog, rules))
    {
        return 1;
    }
    struct Sample
    {
        delve::CardSpec card;
        delve::CardReceipt receipt;
        std::string unit;
        double worth = 0.0;
    };
    std::vector<Sample> samples;
    delve::RandomStream random(1, delve::StreamId::Loot);
    while (static_cast<int>(samples.size()) < count)
    {
        Sample sample;
        delve::CardOrder order;
        order.power = power > 0.0 ? power : delve::kStarterPower + std::floor(66.0 * random.NextUnit());
        sample.card = delve::GenerateCard(rules, fight.catalog, order, random, &sample.receipt);
        const std::vector<std::string> players = PlayersOf(sample.card, fight.catalog);
        if (!players.empty())
        {
            sample.unit = players[static_cast<std::size_t>(random.NextUnit() * static_cast<double>(players.size()))];
            samples.push_back(sample);
        }
    }
    std::atomic<int> next{0};
    const auto work = [&]
    {
        delve::CardBench bench(fight.catalog, fight.aim, situations, 1);
        for (int i = next++; i < count; i = next++)
        {
            Sample& sample = samples[static_cast<std::size_t>(i)];
            sample.worth = bench.Measure(sample.card, sample.unit);
        }
    };
    std::vector<std::thread> threads;
    for (unsigned int i = 1; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
    {
        threads.emplace_back(work);
    }
    work();
    for (std::thread& thread : threads)
    {
        thread.join();
    }

    // Machine-readable, one card per line, for fitting prices.
    const std::string path = "generator-report.csv";
    std::ofstream csv(path);
    csv << "card,base,unit,power,cost,budget,worth,parts\n";
    std::map<std::string, std::vector<double>> byBase;
    std::map<std::string, std::vector<double>> byPart;
    std::map<int, std::vector<double>> byPower;
    std::vector<double> all;
    for (const Sample& sample : samples)
    {
        double spent = 0.0;
        for (const delve::CardReceipt::Line& line : sample.receipt.lines)
        {
            spent += line.points;
        }
        const double ratio = sample.worth / spent;
        all.push_back(ratio);
        byBase[sample.receipt.base].push_back(ratio);
        byPower[static_cast<int>(sample.card.power) / 10 * 10].push_back(ratio);
        csv << sample.card.id << ',' << sample.receipt.base << ',' << sample.unit << ',' << sample.card.power << ',' << sample.card.cost << ','
            << spent << ',' << sample.worth << ',';
        for (const delve::CardReceipt::Line& line : sample.receipt.lines)
        {
            csv << (line.modifier.empty() ? "core" : line.modifier) << ':' << line.points << ' ';
            if (!line.modifier.empty())
            {
                byPart[line.modifier].push_back(ratio);
            }
        }
        csv << '\n';
    }
    const auto print = [](const std::string& name, std::vector<double> ratios)
    {
        std::sort(ratios.begin(), ratios.end());
        const std::size_t n = ratios.size();
        std::printf("  %-16s %5d cards   middle %.2f   from %.2f to %.2f\n", name.c_str(), static_cast<int>(n), ratios[n / 2], ratios[n / 10], ratios[n * 9 / 10]);
    };
    std::printf("What the cards are worth for what they cost. 1.00 is exactly right; the range holds 8 cards in 10.\n\n");
    print("All", all);
    std::printf("\nBy power\n");
    for (const auto& [start, ratios] : byPower)
    {
        print(std::to_string(start) + " to " + std::to_string(start + 9), ratios);
    }
    std::printf("\nBy base\n");
    for (const auto& [name, ratios] : byBase)
    {
        print(name, ratios);
    }
    std::printf("\nCards with this modifier\n");
    for (const auto& [name, ratios] : byPart)
    {
        print(name, ratios);
    }
    std::printf("\nEach card is listed in %s\n", path.c_str());
    return 0;
}

bool LoadAllMilestones(std::vector<delve::MilestoneSpec>& out)
{
    std::string units;
    std::string milestones;
    std::string error;
    delve::UnitCatalog catalog;
    if (!ReadDataFile("units.json", units) || !ReadDataFile("milestones.json", milestones))
    {
        return false;
    }
    if (!delve::LoadUnitCatalog(units, "Data/units.json", catalog, error) ||
        !delve::LoadMilestones(milestones, "Data/milestones.json", catalog, out, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
}

// What each milestone adds on its own, with the same delves played with and without it.
// A milestone that needs another is compared with having only that one.
int RunMilestones(int count, const std::string& subclassList, const std::string& only, bool smallGroups)
{
    std::vector<delve::MilestoneSpec> milestones;
    if (count < 1 || !LoadAllMilestones(milestones))
    {
        return 1;
    }
    std::istringstream names(subclassList);
    std::printf("%-12s %-24s %6s %6s %7s %7s %7s\n", "Subclass", "Milestone", "won", "gain", "dealt", "taken", "healed");
    for (std::string subclass; std::getline(names, subclass, ',');)
    {
        const bool isTank = subclass == "defender" || subclass == "commander" || subclass == "paladin";
        const bool isHealer = subclass == "doctor" || subclass == "apostle";
        const bool isUsualCaster = subclass == "elementalist";
        const std::size_t position = isTank ? 0u : isHealer ? 3u : isUsualCaster ? 2u : 1u;
        std::vector<std::string> party{"defender", "specialist", "elementalist", "doctor"};
        party[position] = subclass;
        TestFight fight;
        delve::DelveSettings settings;
        if (!LoadDelve(party[0] + "," + party[1] + "," + party[2] + "," + party[3], fight, settings, smallGroups))
        {
            return 1;
        }
        const delve::UnitSpec plain = fight.party[position];
        const auto play = [&](const char* name, double comparedWith)
        {
            const DelveSummary summary = RunManyDelves(count, fight, settings);
            const delve::UnitReport& unit = summary.party[position];
            std::printf("%-12s %-24s %6.2f %+6.2f %7.1f %7.1f %7.1f\n", subclass.c_str(), name, summary.averageWon,
                comparedWith < 0.0 ? 0.0 : summary.averageWon - comparedWith, unit.damageDealt, unit.damageTaken, unit.healingDone);
            std::fflush(stdout);
            return summary.averageWon;
        };
        const double baseline = play("(none)", -1.0);
        std::vector<std::pair<std::string, double>> alone;
        for (const delve::MilestoneSpec& milestone : milestones)
        {
            if (milestone.improvesCards || (milestone.pool != subclass && milestone.pool != plain.classId))
            {
                continue;
            }
            // Everything it needs, back to the start of its line.
            std::vector<const delve::MilestoneSpec*> line{&milestone};
            double before = baseline;
            while (!line.back()->needs.empty())
            {
                const auto needed = std::find_if(milestones.begin(), milestones.end(),
                    [&line](const delve::MilestoneSpec& other) { return other.id == line.back()->needs; });
                line.push_back(&*needed);
            }
            if (!only.empty() && ("," + only + ",").find("," + milestone.id + ",") == std::string::npos)
            {
                continue;
            }
            for (const auto& [id, won] : alone)
            {
                before = id == milestone.needs ? won : before;
            }
            const auto take = [&](std::size_t last)
            {
                fight.party[position] = plain;
                bool applies = true;
                for (std::size_t i = line.size(); i-- > last;)
                {
                    applies = delve::ApplyMilestone(fight.party[position], *line[i]) && applies;
                }
                return applies;
            };
            const bool isMeasured = std::any_of(alone.begin(), alone.end(), [&](const auto& entry) { return entry.first == milestone.needs; });
            if (!milestone.needs.empty() && !isMeasured && take(1))
            {
                before = play(("(" + milestone.needs + ")").c_str(), baseline);
            }
            const bool applies = take(0);
            if (!applies)
            {
                std::printf("%-12s %-24s nothing to change\n", subclass.c_str(), milestone.id.c_str());
                continue;
            }
            alone.emplace_back(milestone.id, play(milestone.id.c_str(), before));
        }
    }
    return 0;
}

const char* const kTypeNames[] = {"plain", "slash", "pierce", "blunt", "heat", "cold", "electric", "caustic", "poison", "psychic", "holy"};

// The same rifle with each damage type against each enemy group: damage done per round.
int RunDamageTypes(int count)
{
    TestFight fight;
    if (count < 1 || !LoadTestFight(fight))
    {
        return 1;
    }
    std::printf("%-10s", "Type");
    for (const delve::EnemyGroup& group : fight.catalog.enemyGroups)
    {
        std::printf(" %9s", group.name.c_str());
    }
    std::printf("\n");
    const std::vector<delve::UnitSpec> party = fight.party;
    for (int type = 1; type < static_cast<int>(delve::DamageType::Count); ++type)
    {
        std::printf("%-10s", kTypeNames[type]);
        for (const delve::EnemyGroup& group : fight.catalog.enemyGroups)
        {
            fight.enemies.clear();
            for (const std::string& id : group.units)
            {
                fight.enemies.push_back(*fight.catalog.Find(id));
            }
            fight.party = party;
            for (delve::ActionSpec& action : fight.party[1].actions)
            {
                if (action.kind == delve::ActionKind::Projectile)
                {
                    action.damageType = static_cast<delve::DamageType>(type);
                    const bool isPoison = action.damageType == delve::DamageType::Poison;
                    action.lingerShare = isPoison ? 0.3 : 0.0; // poison does nothing special without it
                    action.lingerTurns = 2;
                }
            }
            double dealt = 0.0;
            double rounds = 0.0;
            for (int i = 0; i < count; ++i)
            {
                const std::uint64_t seed = static_cast<std::uint64_t>(i) + 1;
                const delve::FightReport report = delve::RunAutoFight(delve::BuildRandomArena(seed), fight.party, fight.enemies, fight.aim, seed);
                dealt += report.units[1].damageDealt;
                rounds += report.rounds;
            }
            std::printf(" %9.1f", dealt / rounds);
            std::fflush(stdout);
        }
        std::printf("\n");
    }
    return 0;
}

const char* CoverName(delve::TestCover cover)
{
    switch (cover)
    {
    case delve::TestCover::None: return "none";
    case delve::TestCover::HalfWall: return "half wall";
    case delve::TestCover::Corner: return "corner";
    case delve::TestCover::FullWall: return "full wall";
    }
    return "";
}

// Hit chance for every mix of Perception, distance and cover, as CSV.
int RunHitReport()
{
    delve::AimTuning tuning;
    if (!LoadTuning(tuning))
    {
        return 1;
    }
    constexpr int kSamples = 20000;
    std::printf("perception,cone_degrees,distance_m,cover,exposure,hit_chance,cover_or_wall_chance,margin\n");
    for (const int perception : {6, 10, 14, 18})
    {
        delve::ShotSpec shot;
        shot.coneHalfAngleDegrees = delve::ConeHalfAngleFor(tuning, perception);
        for (const int distance : {5, 10, 15, 20, 30})
        {
            for (const delve::TestCover cover : {delve::TestCover::None, delve::TestCover::HalfWall, delve::TestCover::Corner})
            {
                const delve::CollisionWorld room = delve::BuildTestRoom({static_cast<double>(distance), cover, false});
                const auto aim = delve::FindAimPoint(room, delve::kTestShooterId, delve::kTestEnemyId);
                if (!aim)
                {
                    continue;
                }
                delve::AimPreview preview(delve::kTestShooterId, aim->point, shot, 1);
                preview.AddSamples(room, kSamples);
                std::printf("%d,%.2f,%d,%s,%.2f,%.4f,%.4f,%.4f\n", perception, shot.coneHalfAngleDegrees, distance,
                    CoverName(cover), aim->exposure, preview.HitChance(delve::kTestEnemyId), preview.ObstacleChance(),
                    preview.MarginOfError(delve::kTestEnemyId));
            }
        }
    }
    return 0;
}

int RunSpeedTest()
{
    const delve::CollisionWorld room = delve::BuildTestRoom({15.0, delve::TestCover::Corner, true});
    const auto aim = delve::FindAimPoint(room, delve::kTestShooterId, delve::kTestEnemyId);
    if (!aim)
    {
        return 1;
    }
    constexpr int kShots = 1000000;
    delve::AimPreview preview(delve::kTestShooterId, aim->point, {}, 1);
    const auto start = std::chrono::steady_clock::now();
    preview.AddSamples(room, kShots);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("%.2f million shots per second on one core (%zu creatures, %zu obstacles)\n", kShots / seconds / 1e6,
        room.creatures.size(), room.obstacles.size());
    return 0;
}
}

int main(int argc, char** argv)
{
    const std::string command = argc > 1 ? argv[1] : "";
    if (command == "test")
    {
        return RunTests();
    }
    if (command == "hit-report")
    {
        return RunHitReport();
    }
    if (command == "speed")
    {
        return RunSpeedTest();
    }
    if (command == "fight")
    {
        const bool withCards = std::string(argv[argc - 1]) == "cards";
        const int count = withCards ? argc - 1 : argc;
        return RunOneFight(count > 2 ? std::strtoull(argv[2], nullptr, 10) : 1, count > 3 ? argv[3] : "", count > 4 ? argv[4] : "", withCards);
    }
    if (command == "delves")
    {
        const std::string party = argc > 3 ? argv[3] : "";
        const bool withCards = std::string(argv[argc - 1]) == "cards";
        const std::string last = argv[argc - 1];
        const double generated = last.rfind("generated", 0) == 0 ? std::max(delve::kStarterPower, std::atof(last.substr(9).c_str())) : 0.0;
        return RunDelves(argc > 2 ? std::atoi(argv[2]) : 50, party == "cards" || party == last ? "" : party, withCards, generated);
    }
    if (command == "cards")
    {
        return RunCards(argc > 2 ? std::atoi(argv[2]) : 40, argc > 3 ? argv[3] : "");
    }
    if (command == "card-worth")
    {
        return RunCardWorth(argc > 2 ? std::atoi(argv[2]) : 40);
    }
    if (command == "check-generator")
    {
        return CheckGenerator(argc > 2 ? std::atoi(argv[2]) : 100000);
    }
    if (command == "generate")
    {
        return PrintGenerated(argc > 2 ? std::atoi(argv[2]) : 5, argc > 3 ? std::atof(argv[3]) : 0.0, argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 1);
    }
    if (command == "generator")
    {
        return RunGeneratorReport(argc > 2 ? std::atoi(argv[2]) : 300, argc > 3 ? std::atoi(argv[3]) : 20, argc > 4 ? std::atof(argv[4]) : 0.0);
    }
    if (command == "review-data")
    {
        return WriteReviewData(argc > 2 ? argv[2] : "card-review.json", argc > 3 ? std::atoi(argv[3]) : 60, argc > 4 ? std::atoi(argv[4]) : 200);
    }
    if (command == "roster")
    {
        return RunRoster(argc > 2 ? std::atoi(argv[2]) : 50, std::string(argv[argc - 1]) == "cards");
    }
    if (command == "types")
    {
        return RunDamageTypes(argc > 2 ? std::atoi(argv[2]) : 40);
    }
    if (command == "milestones")
    {
        return RunMilestones(argc > 2 ? std::atoi(argv[2]) : 30, argc > 3 ? argv[3]
            : "berserker,defender,skulker,commander,specialist,sniper,esper,elementalist,illusionist,doctor,tinkerer,biochemist,crusader,apostle,paladin",
            argc > 4 ? argv[4] : "", argc > 5 && std::string(argv[5]) == "small");
    }
    if (command == "fights")
    {
        return RunManyFights(argc > 2 ? std::atoi(argv[2]) : 200, argc > 3 ? argv[3] : "",
            argc > 4 ? argv[4] : "");
    }
    std::printf("Usage: delve <command>\n\n"
                "  test            run the rules tests\n"
                "  hit-report      hit chance by Perception, distance and cover, as CSV\n"
                "  fight [seed] [party] [enemies] [cards]\n"
                "                  play one automated fight and print what happens\n"
                "  fights [count] [party] [enemies]\n"
                "                  play many automated fights and print averages; each side is a\n"
                "                  list such as defender,specialist,elementalist,doctor\n"
                "  delves [count] [party] [cards]\n"
                "                  how many fights in a row a party wins as enemies get stronger,\n"
                "                  with starter decks, without, or with decks of generated cards\n"
                "                  (end with generated20 to generated60 for their power)\n"
                "  cards [count] [cards]\n"
                "                  what each starter card adds, in a deck of nothing else\n"
                "  card-worth [situations]\n"
                "                  what one play of each starter card is worth; a basic action is 10\n"
                "  generate [count] [power] [seed]\n"
                "                  prints generated cards; leave the power out for a mix\n"
                "  check-generator [count]\n"
                "                  generates many cards and checks that every one follows the rules\n"
                "  generator [count] [situations] [power]\n"
                "                  generates cards, measures them, and shows where the prices are off\n"
                "  review-data [file] [situations] [generated]\n"
                "                  writes every starter deck and a spread of generated cards as JSON, for the review page\n"
                "  roster [count] [cards]\n"
                "                  the same for every subclass, each in the slot it is meant for\n"
                "  milestones [count] [subclasses] [milestones] [small]\n"
                "                  what each milestone adds to how far the party gets, against\n"
                "                  groups of five enemies or three stronger ones\n"
                "  types [count]   damage per round with each damage type against each enemy group\n"
                "  speed           how many shots per second the core can resolve\n");
    return command.empty() ? 0 : 1;
}
