#include "DelveCore/CollisionWorld.h"

#include <algorithm>
#include <array>
#include <limits>

namespace delve
{
namespace
{
constexpr double kNoHit = std::numeric_limits<double>::infinity();
constexpr double kEpsilon = 1e-12;

double RayVsSphere(const Vec3& start, const Vec3& direction, const Vec3& center, double radius)
{
    const Vec3 offset = start - center;
    const double c = Dot(offset, offset) - radius * radius;
    if (c <= 0.0)
    {
        return 0.0;
    }
    const double b = Dot(offset, direction);
    const double discriminant = b * b - c;
    if (b >= 0.0 || discriminant < 0.0)
    {
        return kNoHit;
    }
    return -b - std::sqrt(discriminant);
}

double RayVsCapsule(const Vec3& start, const Vec3& direction, const Vec3& a, const Vec3& b, double radius)
{
    double best = std::min(RayVsSphere(start, direction, a, radius), RayVsSphere(start, direction, b, radius));

    const Vec3 axis = b - a;
    const double axisLengthSquared = Dot(axis, axis);
    if (axisLengthSquared < kEpsilon)
    {
        return best;
    }

    const Vec3 offset = start - a;
    const double axisDotOffset = Dot(axis, offset);
    const double axisDotDirection = Dot(axis, direction);

    // Already inside the cylinder part.
    const double along = axisDotOffset / axisLengthSquared;
    if (along >= 0.0 && along <= 1.0)
    {
        const Vec3 fromAxis = offset - axis * along;
        if (Dot(fromAxis, fromAxis) <= radius * radius)
        {
            return 0.0;
        }
    }

    const double qa = axisLengthSquared - axisDotDirection * axisDotDirection;
    if (qa < kEpsilon)
    {
        return best; // moving along the axis, so only the end caps can be hit first
    }
    const double qb = axisLengthSquared * Dot(offset, direction) - axisDotOffset * axisDotDirection;
    const double qc = axisLengthSquared * (Dot(offset, offset) - radius * radius) - axisDotOffset * axisDotOffset;
    const double discriminant = qb * qb - qa * qc;
    if (discriminant < 0.0)
    {
        return best;
    }
    const double distance = (-qb - std::sqrt(discriminant)) / qa;
    const double height = axisDotOffset + distance * axisDotDirection;
    if (distance >= 0.0 && height >= 0.0 && height <= axisLengthSquared)
    {
        best = std::min(best, distance);
    }
    return best;
}

// Box centered on the origin.
double RayVsBox(const Vec3& start, const Vec3& direction, const Vec3& halfSize)
{
    const std::array<double, 3> s{start.x, start.y, start.z};
    const std::array<double, 3> d{direction.x, direction.y, direction.z};
    const std::array<double, 3> h{halfSize.x, halfSize.y, halfSize.z};

    double enter = 0.0;
    double exit = kNoHit;
    for (std::size_t i = 0; i < 3; ++i)
    {
        if (std::abs(d[i]) < kEpsilon)
        {
            if (std::abs(s[i]) > h[i])
            {
                return kNoHit;
            }
            continue;
        }
        const double inverse = 1.0 / d[i];
        const double t0 = (-h[i] - s[i]) * inverse;
        const double t1 = (h[i] - s[i]) * inverse;
        enter = std::max(enter, std::min(t0, t1));
        exit = std::min(exit, std::max(t0, t1));
    }
    return enter <= exit ? enter : kNoHit;
}

// A sphere against a box is a ray against a box with rounded edges:
// three boxes, each grown along one axis, plus a capsule along each of the 12 edges.
double RayVsRoundedBox(const Vec3& start, const Vec3& direction, const Vec3& h, double radius)
{
    if (radius <= 0.0)
    {
        return RayVsBox(start, direction, h);
    }
    const double outer = RayVsBox(start, direction, {h.x + radius, h.y + radius, h.z + radius});
    if (outer == kNoHit)
    {
        return kNoHit;
    }
    if (outer > 0.0)
    {
        // Most hits land on a flat face, away from the rounded edges, and need no further work.
        const Vec3 contact = start + direction * outer;
        const int beyond = (std::abs(contact.x) > h.x ? 1 : 0) + (std::abs(contact.y) > h.y ? 1 : 0) +
            (std::abs(contact.z) > h.z ? 1 : 0);
        if (beyond <= 1)
        {
            return outer;
        }
    }

    double best = RayVsBox(start, direction, {h.x + radius, h.y, h.z});
    best = std::min(best, RayVsBox(start, direction, {h.x, h.y + radius, h.z}));
    best = std::min(best, RayVsBox(start, direction, {h.x, h.y, h.z + radius}));

    for (const double u : {-1.0, 1.0})
    {
        for (const double v : {-1.0, 1.0})
        {
            best = std::min(best, RayVsCapsule(start, direction, {-h.x, u * h.y, v * h.z}, {h.x, u * h.y, v * h.z}, radius));
            best = std::min(best, RayVsCapsule(start, direction, {u * h.x, -h.y, v * h.z}, {u * h.x, h.y, v * h.z}, radius));
            best = std::min(best, RayVsCapsule(start, direction, {u * h.x, v * h.y, -h.z}, {u * h.x, v * h.y, h.z}, radius));
        }
    }
    return best;
}

Vec3 RotateYaw(const Vec3& v, double cosine, double sine)
{
    return {v.x * cosine - v.y * sine, v.x * sine + v.y * cosine, v.z};
}

double SweepVsCreature(const Vec3& start, const Vec3& direction, double radius, const Creature& creature)
{
    const double halfAxis = std::max(0.0, creature.height * 0.5 - creature.radius);
    const Vec3 middle = creature.feet + Vec3{0.0, 0.0, creature.height * 0.5};
    return RayVsCapsule(start, direction, middle - Vec3{0.0, 0.0, halfAxis}, middle + Vec3{0.0, 0.0, halfAxis},
        creature.radius + radius);
}

double SweepVsObstacle(const Vec3& start, const Vec3& direction, double radius, const Obstacle& obstacle)
{
    Vec3 localStart = start - obstacle.center;
    Vec3 localDirection = direction;
    if (obstacle.yawDegrees != 0.0)
    {
        const double yaw = DegreesToRadians(-obstacle.yawDegrees);
        const double cosine = std::cos(yaw);
        const double sine = std::sin(yaw);
        localStart = RotateYaw(localStart, cosine, sine);
        localDirection = RotateYaw(localDirection, cosine, sine);
    }
    return RayVsRoundedBox(localStart, localDirection, obstacle.halfSize, radius);
}
}

const Creature* FindCreature(const CollisionWorld& world, int creatureId)
{
    for (const Creature& creature : world.creatures)
    {
        if (creature.id == creatureId)
        {
            return &creature;
        }
    }
    return nullptr;
}

std::optional<SweepHit> SweepSphere(const CollisionWorld& world, const Vec3& start, const Vec3& direction,
    double maxDistance, double radius, int ignoreCreatureId)
{
    double bestDistance = kNoHit;
    SweepHit best;

    const auto isOpenTo = [&world, ignoreCreatureId](const Obstacle& obstacle)
    {
        if (ignoreCreatureId == kNoCreature)
        {
            return false;
        }
        if (obstacle.ownerId == ignoreCreatureId)
        {
            return true;
        }
        const Creature* mover = obstacle.letsThroughTeam >= 0 ? FindCreature(world, ignoreCreatureId) : nullptr;
        return mover != nullptr && mover->team == obstacle.letsThroughTeam;
    };
    for (const Obstacle& obstacle : world.obstacles)
    {
        if (isOpenTo(obstacle))
        {
            continue;
        }
        const double distance = SweepVsObstacle(start, direction, radius, obstacle);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            best.kind = HitKind::Obstacle;
            best.id = obstacle.id;
        }
    }
    for (const Creature& creature : world.creatures)
    {
        if (creature.id == ignoreCreatureId)
        {
            continue;
        }
        const double distance = SweepVsCreature(start, direction, radius, creature);
        if (distance < bestDistance)
        {
            bestDistance = distance;
            best.kind = HitKind::Creature;
            best.id = creature.id;
        }
    }

    if (bestDistance > maxDistance)
    {
        return std::nullopt;
    }
    best.distance = bestDistance;
    best.position = start + direction * bestDistance;
    return best;
}
}
