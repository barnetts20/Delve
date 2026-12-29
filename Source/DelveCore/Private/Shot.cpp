#include "DelveCore/Shot.h"

#include <algorithm>

namespace delve
{
Vec3 MuzzlePosition(const Creature& shooter)
{
    return shooter.feet + Vec3{0.0, 0.0, shooter.height * 0.78};
}

std::optional<AimSolution> FindAimPoint(const CollisionWorld& world, int shooterId, int targetId)
{
    const Creature* shooter = FindCreature(world, shooterId);
    const Creature* target = FindCreature(world, targetId);
    if (shooter == nullptr || target == nullptr)
    {
        return std::nullopt;
    }

    constexpr int kRows = 13;
    constexpr int kColumns = 7;

    const Vec3 muzzle = MuzzlePosition(*shooter);
    const Vec3 toTarget = target->feet - shooter->feet;
    const Vec3 forward = NormalizeOr({toTarget.x, toTarget.y, 0.0}, {1.0, 0.0, 0.0});
    const Vec3 side{-forward.y, forward.x, 0.0};

    // Look at a grid of points across the target's outline and average the visible ones.
    std::vector<Vec3> visible;
    int total = 0;
    for (int row = 0; row < kRows; ++row)
    {
        const double height = target->height * (row + 0.5) / kRows;
        // The outline narrows at the rounded ends of the capsule.
        const double intoCap = std::max({0.0, target->radius - height, height - (target->height - target->radius)});
        const double halfWidth = std::sqrt(std::max(0.0, target->radius * target->radius - intoCap * intoCap));
        for (int column = 0; column < kColumns; ++column)
        {
            const double across = halfWidth * (2.0 * (column + 0.5) / kColumns - 1.0);
            const Vec3 point = target->feet + side * across + Vec3{0.0, 0.0, height};
            const Vec3 offset = point - muzzle;
            const Vec3 direction = NormalizeOr(offset, forward);
            const std::optional<SweepHit> hit = SweepSphere(world, muzzle, direction, Length(offset) + target->radius, 0.0, shooterId);
            ++total;
            if (hit && hit->kind == HitKind::Creature && hit->id == targetId)
            {
                visible.push_back(point);
            }
        }
    }
    if (visible.empty())
    {
        return std::nullopt;
    }

    Vec3 average;
    for (const Vec3& point : visible)
    {
        average = average + point * (1.0 / static_cast<double>(visible.size()));
    }
    // With cover in the middle, the average can itself be hidden, so aim at the closest visible point.
    const Vec3* closest = &visible.front();
    for (const Vec3& point : visible)
    {
        if (Length(point - average) < Length(*closest - average))
        {
            closest = &point;
        }
    }
    return AimSolution{*closest, static_cast<double>(visible.size()) / total};
}

Vec3 SampleAimCone(const Vec3& aimDirection, double halfAngleDegrees, RandomStream& random)
{
    // Always draw both numbers, so a perfectly accurate shot uses the stream like any other.
    const double angle = DegreesToRadians(halfAngleDegrees) * random.NextUnit();
    const double around = 2.0 * kPi * random.NextUnit();

    const Vec3 reference = std::abs(aimDirection.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0};
    const Vec3 right = NormalizeOr(Cross(reference, aimDirection), {0.0, 1.0, 0.0});
    const Vec3 up = Cross(aimDirection, right);

    const Vec3 offset = right * std::cos(around) + up * std::sin(around);
    return aimDirection * std::cos(angle) + offset * std::sin(angle);
}

std::vector<CombatEvent> ResolveShot(const CollisionWorld& world, int shooterId, const Vec3& aimPoint,
    const ShotSpec& shot, RandomStream& combatRandom)
{
    std::vector<CombatEvent> events;
    const Creature* shooter = FindCreature(world, shooterId);
    if (shooter == nullptr)
    {
        return events;
    }

    const Vec3 muzzle = MuzzlePosition(*shooter);
    const Vec3 aim = NormalizeOr(aimPoint - muzzle, {1.0, 0.0, 0.0});
    const Vec3 direction = SampleAimCone(aim, shot.coneHalfAngleDegrees, combatRandom);
    const std::optional<SweepHit> hit =
        SweepSphere(world, muzzle, direction, shot.range, shot.projectileRadius, shooterId);
    const Vec3 end = hit ? hit->position : muzzle + direction * shot.range;

    events.push_back({CombatEventType::ShotFired, shooterId, kNoCreature, muzzle, end, 0.0});
    if (!hit)
    {
        events.push_back({CombatEventType::ShotMissed, shooterId, kNoCreature, muzzle, end, 0.0});
    }
    else if (hit->kind == HitKind::Creature)
    {
        events.push_back({CombatEventType::CreatureHit, shooterId, hit->id, muzzle, end, shot.damage});
    }
    else
    {
        events.push_back({CombatEventType::ObstacleHit, shooterId, hit->id, muzzle, end, 0.0});
    }
    return events;
}
}
