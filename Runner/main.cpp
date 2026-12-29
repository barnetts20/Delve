#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/AutoFight.h"
#include "DelveCore/SelfTest.h"
#include "DelveCore/TestRoom.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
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
int RunOneFight(std::uint64_t seed)
{
    TestFight fight;
    if (!LoadTestFight(fight))
    {
        return 1;
    }
    delve::CombatEvents log;
    const delve::FightReport report =
        delve::RunAutoFight(delve::BuildRandomArena(seed), fight.party, fight.enemies, fight.aim, seed, &log);
    const auto name = [&report](int id)
    {
        const bool known = id > 0 && id <= static_cast<int>(report.units.size());
        return known ? report.units[static_cast<std::size_t>(id - 1)].unit + "#" + std::to_string(id) : std::string("cover");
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
        case delve::CombatEventType::Reacted: std::printf("     %s reacts: -%.0f\n", source.c_str(), e.amount); break;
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
    std::printf("\n%-14s %8s %8s %10s %8s %12s\n", "Unit", "dealt", "taken", "prevented", "downed", "health left");
    for (const delve::UnitReport& unit : totals)
    {
        std::printf("%-14s %8.1f %8.1f %10.1f %8.2f %11.0f%%\n", unit.unit.c_str(), unit.damageDealt / n, unit.damageTaken / n,
            unit.damagePrevented / n, unit.timesDowned / n, 100 * unit.healthShare / n);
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
        return RunOneFight(argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1);
    }
    if (command == "fights")
    {
        return RunManyFights(argc > 2 ? std::atoi(argv[2]) : 200, argc > 3 ? argv[3] : "",
            argc > 4 ? argv[4] : "");
    }
    std::printf("Usage: delve <command>\n\n"
                "  test            run the rules tests\n"
                "  hit-report      hit chance by Perception, distance and cover, as CSV\n"
                "  fight [seed]    play one automated fight and print what happens\n"
                "  fights [count] [party] [enemies]\n"
                "                  play many automated fights and print averages; each side is a\n"
                "                  list such as defender,specialist,elementalist,doctor\n"
                "  speed           how many shots per second the core can resolve\n");
    return command.empty() ? 0 : 1;
}
