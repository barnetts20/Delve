#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/AutoFight.h"
#include "DelveCore/SelfTest.h"
#include "DelveCore/TestRoom.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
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
    delve::UnitCatalog catalog;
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

// Plays one fight and prints every event, for reading along.
int RunOneFight(std::uint64_t seed, const std::string& partyList, const std::string& enemyList)
{
    TestFight fight;
    if (!LoadTestFight(fight, partyList, enemyList))
    {
        return 1;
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
    for (const delve::CombatEvent& e : log)
    {
        const std::string source = name(e.sourceId);
        const std::string target = name(e.targetId);
        switch (e.type)
        {
        case delve::CombatEventType::RoundStarted: std::printf("\nRound %.0f\n", e.amount); break;
        case delve::CombatEventType::TurnStarted: std::printf(" %s\n", source.c_str()); break;
        case delve::CombatEventType::Moved: std::printf("   moves %.1f m to (%.1f, %.1f)\n", e.amount, e.to.x, e.to.y); break;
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
    for (delve::UnitReport& unit : summary.party)
    {
        unit.damageDealt /= fights;
        unit.damageTaken /= fights;
        unit.damagePrevented /= fights;
        unit.healingDone /= fights;
    }
    return summary;
}

bool LoadDelve(const std::string& partyList, TestFight& fight, delve::DelveSettings& settings)
{
    if (!LoadTestFight(fight, partyList))
    {
        return false;
    }
    for (const char* group : {"brute,brute,gunner,gunner,gunner", "brute,brute,brute,brute,brute", "gunner,gunner,gunner,gunner,gunner"})
    {
        TestFight other;
        if (!LoadTestFight(other, "", group))
        {
            return false;
        }
        settings.enemyGroups.push_back(other.enemies);
    }
    return true;
}

// How deep one party gets when fights keep coming.
int RunDelves(int count, const std::string& partyList)
{
    TestFight fight;
    delve::DelveSettings settings;
    if (count < 1 || !LoadDelve(partyList, fight, settings))
    {
        return 1;
    }
    const DelveSummary summary = RunManyDelves(count, fight, settings);
    std::printf("Fights won   average %.1f, median %d, best %d\n", summary.averageWon, summary.medianWon, summary.bestWon);
    std::printf("Rounds       %.1f per fight\n\n%-14s %8s %8s %10s %8s\n", summary.roundsPerFight, "Per fight", "dealt", "taken", "prevented", "healed");
    for (const delve::UnitReport& unit : summary.party)
    {
        std::printf("%-14s %8.1f %8.1f %10.1f %8.1f\n", unit.unit.c_str(), unit.damageDealt, unit.damageTaken, unit.damagePrevented, unit.healingDone);
    }
    return 0;
}

// Tries every subclass in the slot it is meant for, with the rest of the party unchanged.
int RunRoster(int count)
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
            if (count < 1 || !LoadDelve(party, fight, settings))
            {
                return 1;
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
        return RunOneFight(argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1, argc > 3 ? argv[3] : "", argc > 4 ? argv[4] : "");
    }
    if (command == "delves")
    {
        return RunDelves(argc > 2 ? std::atoi(argv[2]) : 50, argc > 3 ? argv[3] : "");
    }
    if (command == "roster")
    {
        return RunRoster(argc > 2 ? std::atoi(argv[2]) : 50);
    }
    if (command == "fights")
    {
        return RunManyFights(argc > 2 ? std::atoi(argv[2]) : 200, argc > 3 ? argv[3] : "",
            argc > 4 ? argv[4] : "");
    }
    std::printf("Usage: delve <command>\n\n"
                "  test            run the rules tests\n"
                "  hit-report      hit chance by Perception, distance and cover, as CSV\n"
                "  fight [seed] [party] [enemies]\n"
                "                  play one automated fight and print what happens\n"
                "  fights [count] [party] [enemies]\n"
                "                  play many automated fights and print averages; each side is a\n"
                "                  list such as defender,specialist,elementalist,doctor\n"
                "  delves [count] [party]\n"
                "                  how many fights in a row a party wins as enemies get stronger\n"
                "  roster [count]  the same for every subclass, each in the slot it is meant for\n"
                "  speed           how many shots per second the core can resolve\n");
    return command.empty() ? 0 : 1;
}
