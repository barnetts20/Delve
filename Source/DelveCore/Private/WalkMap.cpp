#include "DelveCore/WalkMap.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <utility>

namespace delve
{
namespace
{
constexpr double kUnreachable = std::numeric_limits<double>::infinity();
constexpr double kStepHeight = 0.3; // anything lower can be walked over

double FlatDistanceToObstacle(double x, double y, const Obstacle& obstacle)
{
    const double yaw = DegreesToRadians(obstacle.yawDegrees);
    const double cosine = std::cos(yaw);
    const double sine = std::sin(yaw);
    const double dx = x - obstacle.center.x;
    const double dy = y - obstacle.center.y;
    const double outsideX = std::max(0.0, std::abs(dx * cosine + dy * sine) - obstacle.halfSize.x);
    const double outsideY = std::max(0.0, std::abs(-dx * sine + dy * cosine) - obstacle.halfSize.y);
    return std::hypot(outsideX, outsideY);
}
}

WalkMap::WalkMap(const CollisionWorld& world, const WalkBounds& inBounds, int moverId, double maxDistance)
    : bounds(inBounds)
{
    columns = std::max(1, static_cast<int>(std::ceil((bounds.maxX - bounds.minX) / kCellSize)));
    rows = std::max(1, static_cast<int>(std::ceil((bounds.maxY - bounds.minY) / kCellSize)));
    const std::size_t cells = static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows);
    blocked.assign(cells, 0);
    distance.assign(cells, kUnreachable);
    cameFrom.assign(cells, -1);

    const Creature* mover = FindCreature(world, moverId);
    if (mover == nullptr)
    {
        return;
    }
    start = mover->feet;
    floorHeight = mover->feet.z;
    startCell = CellAt(start.x, start.y);
    if (startCell < 0)
    {
        return;
    }

    const auto blockNear = [this](double x, double y, double reach, auto&& isBlocked)
    {
        const int firstColumn = std::max(0, static_cast<int>((x - reach - bounds.minX) / kCellSize));
        const int lastColumn = std::min(columns - 1, static_cast<int>((x + reach - bounds.minX) / kCellSize));
        const int firstRow = std::max(0, static_cast<int>((y - reach - bounds.minY) / kCellSize));
        const int lastRow = std::min(rows - 1, static_cast<int>((y + reach - bounds.minY) / kCellSize));
        for (int row = firstRow; row <= lastRow; ++row)
        {
            for (int column = firstColumn; column <= lastColumn; ++column)
            {
                const int cell = row * columns + column;
                const Vec3 center = CellCenter(cell);
                if (isBlocked(center.x, center.y))
                {
                    blocked[static_cast<std::size_t>(cell)] = 1;
                }
            }
        }
    };
    for (const Obstacle& obstacle : world.obstacles)
    {
        const double bottom = obstacle.center.z - obstacle.halfSize.z;
        const double top = obstacle.center.z + obstacle.halfSize.z;
        if (obstacle.ownerId == moverId || obstacle.letsThroughTeam == mover->team || top <= floorHeight + kStepHeight || bottom >= floorHeight + mover->height)
        {
            continue;
        }
        const double reach = std::hypot(obstacle.halfSize.x, obstacle.halfSize.y) + mover->radius + kCellSize;
        blockNear(obstacle.center.x, obstacle.center.y, reach,
            [&](double x, double y) { return FlatDistanceToObstacle(x, y, obstacle) < mover->radius; });
    }
    for (const Creature& other : world.creatures)
    {
        if (other.id == moverId)
        {
            continue;
        }
        const double reach = other.radius + mover->radius;
        blockNear(other.feet.x, other.feet.y, reach + kCellSize,
            [&](double x, double y) { return std::hypot(x - other.feet.x, y - other.feet.y) < reach; });
    }

    using Entry = std::pair<double, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    // Count the step from the real position to the cell's center, so a straightened path
    // is never longer than the distance measured here.
    const double toCenter = Length(CellCenter(startCell) - start);
    distance[static_cast<std::size_t>(startCell)] = toCenter;
    open.push({toCenter, startCell});
    const double diagonal = std::sqrt(2.0) * kCellSize;
    while (!open.empty())
    {
        const auto [travelled, cell] = open.top();
        open.pop();
        if (travelled > distance[static_cast<std::size_t>(cell)])
        {
            continue;
        }
        const int column = cell % columns;
        const int row = cell / columns;
        const auto isFree = [&](int atColumn, int atRow)
        {
            return atColumn >= 0 && atColumn < columns && atRow >= 0 && atRow < rows &&
                blocked[static_cast<std::size_t>(atRow * columns + atColumn)] == 0;
        };
        for (int stepRow = -1; stepRow <= 1; ++stepRow)
        {
            for (int stepColumn = -1; stepColumn <= 1; ++stepColumn)
            {
                const bool isDiagonal = stepRow != 0 && stepColumn != 0;
                if ((stepRow == 0 && stepColumn == 0) || !isFree(column + stepColumn, row + stepRow) ||
                    (isDiagonal && (!isFree(column + stepColumn, row) || !isFree(column, row + stepRow))))
                {
                    continue;
                }
                const double total = travelled + (isDiagonal ? diagonal : kCellSize);
                const int next = (row + stepRow) * columns + column + stepColumn;
                if (total <= maxDistance && total < distance[static_cast<std::size_t>(next)])
                {
                    distance[static_cast<std::size_t>(next)] = total;
                    cameFrom[static_cast<std::size_t>(next)] = cell;
                    open.push({total, next});
                }
            }
        }
    }
}

int WalkMap::CellAt(double x, double y) const
{
    const int column = static_cast<int>(std::floor((x - bounds.minX) / kCellSize));
    const int row = static_cast<int>(std::floor((y - bounds.minY) / kCellSize));
    return column >= 0 && column < columns && row >= 0 && row < rows ? row * columns + column : -1;
}

Vec3 WalkMap::CellCenter(int cell) const
{
    return {bounds.minX + (cell % columns + 0.5) * kCellSize, bounds.minY + (cell / columns + 0.5) * kCellSize, floorHeight};
}

bool WalkMap::IsLineWalkable(const Vec3& from, const Vec3& to) const
{
    const int steps = std::max(1, static_cast<int>(std::ceil(Length(to - from) / (kCellSize * 0.4))));
    for (int i = 0; i <= steps; ++i)
    {
        const Vec3 point = from + (to - from) * (static_cast<double>(i) / steps);
        const int cell = CellAt(point.x, point.y);
        if (cell < 0 || (cell != startCell && blocked[static_cast<std::size_t>(cell)] != 0))
        {
            return false;
        }
    }
    return true;
}

bool WalkMap::CanReach(const Vec3& destination) const
{
    const int cell = CellAt(destination.x, destination.y);
    return cell >= 0 && distance[static_cast<std::size_t>(cell)] < kUnreachable;
}

WalkPath WalkMap::PathTo(const Vec3& destination) const
{
    WalkPath path;
    if (!CanReach(destination))
    {
        return path;
    }
    const int goal = CellAt(destination.x, destination.y);
    if (goal == startCell)
    {
        path.points.push_back(start); // a move inside one cell isn't worth making
        return path;
    }
    std::vector<Vec3> cells;
    for (int cell = goal; cell != startCell; cell = cameFrom[static_cast<std::size_t>(cell)])
    {
        cells.push_back(CellCenter(cell));
    }
    cells.push_back(start);
    std::reverse(cells.begin(), cells.end());

    // Keep only the corners: from each point, jump to the farthest one that can be walked to directly.
    path.points.push_back(start);
    std::size_t at = 0;
    while (at + 1 < cells.size())
    {
        std::size_t next = cells.size() - 1;
        while (next > at + 1 && !IsLineWalkable(cells[at], cells[next]))
        {
            --next;
        }
        path.length += Length(cells[next] - cells[at]);
        path.points.push_back(cells[next]);
        at = next;
    }
    return path;
}

std::vector<Vec3> WalkMap::ReachableSpots(double spacing) const
{
    std::vector<Vec3> spots;
    const int step = std::max(1, static_cast<int>(std::lround(spacing / kCellSize)));
    for (int row = step / 2; row < rows; row += step)
    {
        for (int column = step / 2; column < columns; column += step)
        {
            const int cell = row * columns + column;
            if (distance[static_cast<std::size_t>(cell)] < kUnreachable)
            {
                spots.push_back(CellCenter(cell));
            }
        }
    }
    return spots;
}
}
