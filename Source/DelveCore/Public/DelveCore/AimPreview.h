#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Shot.h"

#include <cstdint>
#include <vector>

namespace delve
{
struct CreatureHitCount
{
    int creatureId = kNoCreature;
    int hits = 0;
};

// Estimates hit chances by firing test shots through the real resolver.
// Add a few samples per frame and the estimate gets steadier over time.
// It has its own random stream, so aiming never changes or reveals the real shot.
class AimPreview
{
public:
    DELVECORE_API AimPreview(int shooterId, const Vec3& aimPoint, const ShotSpec& shot, std::uint64_t seed);

    DELVECORE_API void AddSamples(const CollisionWorld& world, int count);

    DELVECORE_API double HitChance(int creatureId) const;
    DELVECORE_API double ObstacleChance() const;

    // The true chance is within this distance of HitChance about 95% of the time.
    DELVECORE_API double MarginOfError(int creatureId) const;

    int SampleCount() const { return samples; }
    const std::vector<CreatureHitCount>& HitCounts() const { return creatureHits; }

private:
    int shooterId = kNoCreature;
    Vec3 aimPoint;
    ShotSpec shot;
    RandomStream random;
    std::vector<CreatureHitCount> creatureHits;
    int obstacleHits = 0;
    int samples = 0;
};
}
