#include "DelveCore/TestRoom.h"

namespace delve
{
CollisionWorld BuildTestRoom(const TestRoomOptions& options)
{
    CollisionWorld world;
    world.creatures.push_back({kTestShooterId, 0, {0.0, 0.0, 0.0}});
    world.creatures.push_back({kTestEnemyId, 1, {options.distance, 0.0, 0.0}});
    if (options.allyNearLineOfFire)
    {
        world.creatures.push_back({kTestAllyId, 0, {options.distance * 0.5, 0.55, 0.0}});
    }

    // Floor, with its top at height 0, and a back wall behind the enemy.
    world.obstacles.push_back({100, {25.0, 0.0, -0.1}, {35.0, 15.0, 0.1}});
    world.obstacles.push_back({101, {options.distance + 4.0, 0.0, 1.5}, {0.1, 8.0, 1.5}});

    const double coverX = options.distance - 0.9;
    switch (options.cover)
    {
    case TestCover::None:
        break;
    case TestCover::HalfWall:
        world.obstacles.push_back({102, {coverX, 0.0, 0.5}, {0.1, 1.0, 0.5}});
        break;
    case TestCover::Corner:
        world.obstacles.push_back({102, {coverX, -1.0, 1.25}, {0.1, 1.0, 1.25}});
        break;
    case TestCover::FullWall:
        world.obstacles.push_back({102, {coverX, 0.0, 1.25}, {0.1, 1.0, 1.25}});
        break;
    }
    return world;
}
}
