#include "DelveCore/AimPreview.h"

namespace delve
{
AimPreview::AimPreview(int inShooterId, const Vec3& inAimPoint, const ShotSpec& inShot, std::uint64_t seed)
    : shooterId(inShooterId)
    , aimPoint(inAimPoint)
    , shot(inShot)
    , random(seed, StreamId::Preview)
{
}

void AimPreview::AddSamples(const CollisionWorld& world, int count)
{
    for (int i = 0; i < count; ++i)
    {
        ++samples;
        for (const CombatEvent& combatEvent : ResolveShot(world, shooterId, aimPoint, shot, random))
        {
            if (combatEvent.type == CombatEventType::ObstacleHit)
            {
                ++obstacleHits;
            }
            else if (combatEvent.type == CombatEventType::CreatureHit)
            {
                bool counted = false;
                for (CreatureHitCount& entry : creatureHits)
                {
                    if (entry.creatureId == combatEvent.targetId)
                    {
                        ++entry.hits;
                        counted = true;
                        break;
                    }
                }
                if (!counted)
                {
                    creatureHits.push_back({combatEvent.targetId, 1});
                }
            }
        }
    }
}

double AimPreview::HitChance(int creatureId) const
{
    for (const CreatureHitCount& entry : creatureHits)
    {
        if (entry.creatureId == creatureId)
        {
            return static_cast<double>(entry.hits) / samples;
        }
    }
    return 0.0;
}

double AimPreview::ObstacleChance() const
{
    return samples > 0 ? static_cast<double>(obstacleHits) / samples : 0.0;
}

double AimPreview::MarginOfError(int creatureId) const
{
    if (samples == 0)
    {
        return 1.0;
    }
    // Agresti-Coull: stays sensible when the estimate is 0% or 100%.
    const double z = 1.96;
    const double adjustedCount = samples + z * z;
    const double adjustedChance = (HitChance(creatureId) * samples + z * z * 0.5) / adjustedCount;
    return z * std::sqrt(adjustedChance * (1.0 - adjustedChance) / adjustedCount);
}
}
