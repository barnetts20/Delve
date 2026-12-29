#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/SelfTest.h"
#include "DelveCore/TestRoom.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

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

bool LoadTuning(delve::AimTuning& tuning)
{
    const std::string path = std::string(DELVE_DATA_DIR) + "/aim.json";
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "Can't open %s\n", path.c_str());
        return false;
    }
    std::ostringstream contents;
    contents << file.rdbuf();
    std::string error;
    if (!delve::LoadAimTuning(contents.str(), "Data/aim.json", tuning, error))
    {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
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
    std::printf("Usage: delve <command>\n\n"
                "  test         run the rules tests\n"
                "  hit-report   hit chance by Perception, distance and cover, as CSV\n"
                "  speed        how many shots per second the core can resolve\n");
    return command.empty() ? 0 : 1;
}
