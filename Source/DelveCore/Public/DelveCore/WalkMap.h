#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/CollisionWorld.h"

#include <vector>

namespace delve
{
struct WalkBounds
{
    double minX = 0.0;
    double minY = 0.0;
    double maxX = 0.0;
    double maxY = 0.0;
};

struct WalkPath
{
    std::vector<Vec3> points; // starts at the mover's position
    double length = 0.0;      // meters
};

// Everywhere one creature can walk from where it stands, within a distance.
// It searches a fine grid, then straightens the paths so movement isn't locked to it.
class WalkMap
{
public:
    static constexpr double kCellSize = 0.25;

    DELVECORE_API WalkMap(const CollisionWorld& world, const WalkBounds& bounds, int moverId, double maxDistance);

    DELVECORE_API bool CanReach(const Vec3& destination) const;

    // Empty when the destination can't be reached.
    DELVECORE_API WalkPath PathTo(const Vec3& destination) const;

    // Reachable spots about this far apart, for AI and for showing the movement area.
    DELVECORE_API std::vector<Vec3> ReachableSpots(double spacing) const;

private:
    int CellAt(double x, double y) const;
    Vec3 CellCenter(int cell) const;
    bool IsLineWalkable(const Vec3& from, const Vec3& to) const;

    WalkBounds bounds;
    int columns = 0;
    int rows = 0;
    double floorHeight = 0.0;
    Vec3 start;
    int startCell = -1;
    std::vector<char> blocked;
    std::vector<double> distance;
    std::vector<int> cameFrom;
};
}
