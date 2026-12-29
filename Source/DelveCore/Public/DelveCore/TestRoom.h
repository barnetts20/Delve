#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/CollisionWorld.h"

namespace delve
{
// The first room: one shooter, one enemy, and optional cover and ally.
// The command-line report and the Unreal test actor both build it from here.
enum class TestCover
{
    None,
    HalfWall, // waist-high wall in front of the enemy
    Corner,   // tall wall that hides one side of the enemy
    FullWall  // hides the enemy completely
};

struct TestRoomOptions
{
    double distance = 10.0;
    TestCover cover = TestCover::None;
    bool allyNearLineOfFire = false;
};

inline constexpr int kTestShooterId = 1;
inline constexpr int kTestEnemyId = 2;
inline constexpr int kTestAllyId = 3;

DELVECORE_API CollisionWorld BuildTestRoom(const TestRoomOptions& options);
}
