#include "DelveCore/SelfTest.h"

#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/Json.h"
#include "DelveCore/Shot.h"
#include "DelveCore/TestRoom.h"

#include <algorithm>
#include <cmath>

namespace delve
{
namespace
{
class TestContext
{
public:
    explicit TestContext(std::vector<std::string>& inFailures)
        : failures(inFailures)
    {
    }

    void IsTrue(bool condition, const std::string& what)
    {
        if (!condition)
        {
            failures.push_back(what);
        }
    }

    void IsNear(double actual, double expected, double tolerance, const std::string& what)
    {
        if (!(std::abs(actual - expected) <= tolerance))
        {
            failures.push_back(what + ": expected " + std::to_string(expected) + ", got " + std::to_string(actual));
        }
    }

private:
    std::vector<std::string>& failures;
};

// Slow but obviously correct: how far a point is from a shape's surface (0 when inside).
double DistanceToCreature(const Vec3& point, const Creature& creature)
{
    const double low = creature.feet.z + creature.radius;
    const double high = creature.feet.z + creature.height - creature.radius;
    const Vec3 onAxis{creature.feet.x, creature.feet.y, std::clamp(point.z, low, high)};
    return std::max(0.0, Length(point - onAxis) - creature.radius);
}

double DistanceToObstacle(const Vec3& point, const Obstacle& obstacle)
{
    const Vec3 offset = point - obstacle.center;
    const double yaw = DegreesToRadians(obstacle.yawDegrees);
    const Vec3 local{offset.x * std::cos(yaw) + offset.y * std::sin(yaw),
        -offset.x * std::sin(yaw) + offset.y * std::cos(yaw), offset.z};
    const Vec3 outside{std::max(0.0, std::abs(local.x) - obstacle.halfSize.x),
        std::max(0.0, std::abs(local.y) - obstacle.halfSize.y), std::max(0.0, std::abs(local.z) - obstacle.halfSize.z)};
    return Length(outside);
}

double DistanceToWorld(const Vec3& point, const CollisionWorld& world)
{
    double best = 1e9;
    for (const Creature& creature : world.creatures)
    {
        best = std::min(best, DistanceToCreature(point, creature));
    }
    for (const Obstacle& obstacle : world.obstacles)
    {
        best = std::min(best, DistanceToObstacle(point, obstacle));
    }
    return best;
}

void SweepHitsKnownDistances(TestContext& test)
{
    CollisionWorld world;
    world.creatures.push_back({7, 0, {10.0, 0.0, 0.0}, 0.5, 2.0});
    world.obstacles.push_back({9, {0.0, 10.0, 1.0}, {1.0, 1.0, 1.0}, 45.0});

    const Vec3 start{0.0, 0.0, 1.0};
    const auto creature = SweepSphere(world, start, {1.0, 0.0, 0.0}, 100.0, 0.1);
    test.IsTrue(creature && creature->kind == HitKind::Creature && creature->id == 7, "ray along X hits the creature");
    test.IsNear(creature ? creature->distance : -1.0, 9.4, 1e-9, "distance to the creature");

    // A 2 m box turned by 45 degrees points a corner at the shooter, sqrt(2) m from its center.
    const auto corner = SweepSphere(world, start, {0.0, 1.0, 0.0}, 100.0, 0.1);
    test.IsNear(corner ? corner->distance : -1.0, 10.0 - std::sqrt(2.0) - 0.1, 1e-9, "distance to the box corner");

    test.IsTrue(!SweepSphere(world, start, {1.0, 0.0, 0.0}, 9.0, 0.1), "nothing is hit beyond the maximum distance");
    test.IsTrue(!SweepSphere(world, start, {1.0, 0.0, 0.0}, 100.0, 0.1, 7), "an ignored creature is not hit");
    test.IsTrue(!SweepSphere(world, start, {-1.0, 0.0, 0.0}, 100.0, 0.1), "nothing is hit behind the start");
}

void SweepMatchesSlowMethod(TestContext& test)
{
    // Random scenes: at the reported contact the sphere must just touch something,
    // and at every earlier point along the path it must touch nothing.
    RandomStream random(2024, StreamId::Floor);
    int hits = 0;
    int badContacts = 0;
    int missedEarlier = 0;
    for (int scene = 0; scene < 400; ++scene)
    {
        CollisionWorld world;
        for (int i = 0; i < 8; ++i)
        {
            // Radius up to 0.6 and height from 1.2, so no creature is wider than it is tall.
            world.creatures.push_back({i, 0, {random.NextUnit() * 12 - 6, random.NextUnit() * 12 - 6, random.NextUnit()},
                0.2 + random.NextUnit() * 0.4, 1.2 + random.NextUnit()});
            world.obstacles.push_back({i, {random.NextUnit() * 12 - 6, random.NextUnit() * 12 - 6, random.NextUnit() * 2},
                {0.1 + random.NextUnit(), 0.1 + random.NextUnit(), 0.1 + random.NextUnit()}, random.NextUnit() * 360});
        }
        const double radius = scene % 4 == 0 ? 0.0 : random.NextUnit() * 0.4;
        const Vec3 start{-9.0, random.NextUnit() * 12 - 6, random.NextUnit() * 3};
        const Vec3 through{random.NextUnit() * 12 - 6, random.NextUnit() * 12 - 6, random.NextUnit() * 2};
        const Vec3 direction = NormalizeOr(through - start, {1.0, 0.0, 0.0});
        const auto hit = SweepSphere(world, start, direction, 25.0, radius);
        const double travelled = hit ? hit->distance : 25.0;
        if (hit)
        {
            ++hits;
            badContacts += std::abs(DistanceToWorld(hit->position, world) - radius) > 1e-6 ? 1 : 0;
        }
        for (double distance = 0.0; distance < travelled - 0.001; distance += 0.02)
        {
            if (DistanceToWorld(start + direction * distance, world) < radius - 1e-6)
            {
                ++missedEarlier;
                break;
            }
        }
    }
    test.IsTrue(hits > 200, "enough random scenes produce a hit to be a useful test");
    test.IsTrue(badContacts == 0, std::to_string(badContacts) + " contacts are not on a surface");
    test.IsTrue(missedEarlier == 0, std::to_string(missedEarlier) + " sweeps passed through something first");
}

void RandomStreamsAreFixedAndSeparate(TestContext& test)
{
    // Published reference output for PCG32 with seed 42 and sequence 54.
    // It pins the numbers, so a compiler or platform change can't alter them unnoticed.
    RandomStream reference(42, static_cast<StreamId>(54));
    const std::uint32_t expected[] = {0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu};
    for (const std::uint32_t value : expected)
    {
        test.IsTrue(reference.NextUInt32() == value, "PCG32 reference value " + std::to_string(value));
    }

    RandomStream loot(5, StreamId::Loot);
    RandomStream combat(5, StreamId::Combat);
    int same = 0;
    for (int i = 0; i < 1000; ++i)
    {
        same += loot.NextUInt32() == combat.NextUInt32() ? 1 : 0;
    }
    test.IsTrue(same < 5, "loot and combat streams differ for the same seed");
}

void AimConeStaysInsideItsAngle(TestContext& test)
{
    RandomStream random(1, StreamId::Combat);
    for (const Vec3& aim : {Vec3{1.0, 0.0, 0.0}, Vec3{0.0, 0.0, 1.0}, NormalizeOr({1.0, -2.0, 0.5}, {})})
    {
        double widest = 0.0;
        double total = 0.0;
        double worstLength = 0.0;
        constexpr int kShots = 20000;
        for (int i = 0; i < kShots; ++i)
        {
            const Vec3 direction = SampleAimCone(aim, 5.0, random);
            const double angle = std::atan2(Length(Cross(aim, direction)), Dot(aim, direction)) * 180.0 / kPi;
            widest = std::max(widest, angle);
            total += angle;
            worstLength = std::max(worstLength, std::abs(Length(direction) - 1.0));
        }
        test.IsTrue(widest <= 5.0 + 1e-9 && widest > 4.9, "the cone is filled to its edge and no further");
        test.IsNear(total / kShots, 2.5, 0.05, "average angle away from the aim line");
        test.IsNear(worstLength, 0.0, 1e-9, "directions stay normalized");
    }
}

void HitChanceMatchesTheory(TestContext& test)
{
    // Against a round target, the hit chance is the target's apparent angle divided by the cone's angle.
    CollisionWorld world;
    world.creatures.push_back({1, 0, {0.0, 0.0, 0.0}});
    const double muzzleHeight = MuzzlePosition(world.creatures[0]).z;
    world.creatures.push_back({2, 1, {12.0, 0.0, muzzleHeight - 0.5}, 0.5, 1.0});

    ShotSpec shot;
    shot.coneHalfAngleDegrees = 6.0;
    AimPreview preview(1, {12.0, 0.0, muzzleHeight}, shot, 99);
    preview.AddSamples(world, 100000);

    const double apparentAngle = std::asin((0.5 + shot.projectileRadius) / 12.0) * 180.0 / kPi;
    test.IsNear(preview.HitChance(2), apparentAngle / 6.0, 0.006, "hit chance against a ball");
}

void CoverAndAlliesBlockShots(TestContext& test)
{
    ShotSpec perfect;
    perfect.coneHalfAngleDegrees = 0.0;
    RandomStream random(3, StreamId::Combat);

    const CollisionWorld open = BuildTestRoom({});
    const auto openAim = FindAimPoint(open, kTestShooterId, kTestEnemyId);
    test.IsTrue(openAim && openAim->exposure > 0.99, "an enemy in the open is fully visible");
    if (openAim)
    {
        const auto events = ResolveShot(open, kTestShooterId, openAim->point, perfect, random);
        test.IsTrue(events.size() == 2 && events[1].type == CombatEventType::CreatureHit && events[1].targetId == kTestEnemyId,
            "a perfect shot in the open hits the enemy");
        test.IsNear(events.back().amount, perfect.damage, 0.0, "the hit carries the shot's damage");
    }

    for (const TestCover cover : {TestCover::HalfWall, TestCover::Corner})
    {
        const CollisionWorld room = BuildTestRoom({10.0, cover, false});
        const auto aim = FindAimPoint(room, kTestShooterId, kTestEnemyId);
        test.IsTrue(aim && aim->exposure > 0.2 && aim->exposure < 0.8, "cover hides part of the enemy");
        if (aim)
        {
            const auto events = ResolveShot(room, kTestShooterId, aim->point, perfect, random);
            test.IsTrue(events.back().type == CombatEventType::CreatureHit, "a perfect shot hits the part that shows");
        }
        const auto blocked = ResolveShot(room, kTestShooterId, {10.0, -0.2, 0.3}, perfect, random);
        test.IsTrue(blocked.back().type == CombatEventType::ObstacleHit, "a shot at the hidden part hits the cover");
    }

    const CollisionWorld walled = BuildTestRoom({10.0, TestCover::FullWall, false});
    test.IsTrue(!FindAimPoint(walled, kTestShooterId, kTestEnemyId), "a fully hidden enemy can't be aimed at");

    const CollisionWorld crowded = BuildTestRoom({10.0, TestCover::None, true});
    const Creature* ally = FindCreature(crowded, kTestAllyId);
    const auto friendlyFire = ResolveShot(crowded, kTestShooterId, ally->feet + Vec3{0.0, 0.0, 0.9}, perfect, random);
    test.IsTrue(friendlyFire.back().type == CombatEventType::CreatureHit && friendlyFire.back().targetId == kTestAllyId,
        "a shot at an ally hits the ally");
}

void PreviewNeverTouchesCombat(TestContext& test)
{
    const CollisionWorld room = BuildTestRoom({10.0, TestCover::HalfWall, true});
    const auto aim = FindAimPoint(room, kTestShooterId, kTestEnemyId);
    if (!aim)
    {
        test.IsTrue(false, "the enemy can be aimed at");
        return;
    }
    const ShotSpec shot;

    RandomStream first(77, StreamId::Combat);
    RandomStream second(77, StreamId::Combat);
    const auto without = ResolveShot(room, kTestShooterId, aim->point, shot, first);
    AimPreview preview(kTestShooterId, aim->point, shot, 77);
    preview.AddSamples(room, 500);
    const auto with = ResolveShot(room, kTestShooterId, aim->point, shot, second);

    test.IsTrue(without.size() == with.size() && Length(without.back().to - with.back().to) == 0.0,
        "the same seed gives the same shot, with or without a preview");

    double total = preview.ObstacleChance();
    for (const CreatureHitCount& entry : preview.HitCounts())
    {
        total += preview.HitChance(entry.creatureId);
    }
    test.IsTrue(total <= 1.0 + 1e-9, "preview chances never add up to more than 100%");
}

void AccuracyLoadsAndNarrowsTheCone(TestContext& test)
{
    const std::string good =
        "{\n \"coneHalfAngleDegrees\": 4.0,\n \"referencePerception\": 10,\n \"changePerPoint\": 0.07,\n"
        " \"minimumDegrees\": 0.25,\n \"maximumDegrees\": 12\n}";
    AimTuning tuning;
    std::string error;
    test.IsTrue(LoadAimTuning(good, "good.json", tuning, error), "valid tuning loads: " + error);
    test.IsNear(ConeHalfAngleFor(tuning, 10.0), 4.0, 1e-12, "cone at the reference Perception");
    test.IsTrue(ConeHalfAngleFor(tuning, 15.0) < ConeHalfAngleFor(tuning, 10.0), "more Perception narrows the cone");
    test.IsNear(ConeHalfAngleFor(tuning, 90.0), 0.25, 1e-12, "the cone never goes below its minimum");

    const auto fails = [&test](const std::string& json, const std::string& expected)
    {
        AimTuning unused;
        std::string message;
        test.IsTrue(!LoadAimTuning(json, "bad.json", unused, message), "bad tuning is rejected: " + expected);
        test.IsTrue(message == expected, "error reads \"" + expected + "\", got \"" + message + "\"");
    };
    std::string missing = good;
    missing.erase(missing.find(" \"changePerPoint\": 0.07,\n"), 25);
    fails(missing, "bad.json:1: missing field \"changePerPoint\"");
    std::string typo = good;
    typo.replace(typo.find("minimum"), 7, "minimun");
    fails(typo, "bad.json:5: unknown field \"minimunDegrees\"");
    std::string negative = good;
    negative.replace(negative.find("4.0"), 3, "-4.0");
    fails(negative, "bad.json:2: \"coneHalfAngleDegrees\" is out of range");
    fails("{\n \"a\": 1\n \"b\": 2\n}", "bad.json:3: expected ',' or '}'");
    fails("[1, 2", "bad.json:1: expected ',' or ']'");
    fails("{\"a\": \"open", "bad.json:1: text is missing its closing quote");
    fails("", "bad.json:1: expected a value");
}
}

std::vector<SelfTestResult> RunSelfTests()
{
    struct Entry
    {
        const char* name;
        void (*run)(TestContext&);
    };
    const Entry entries[] = {
        {"Sweep hits known distances", SweepHitsKnownDistances},
        {"Sweep matches a slow reference method", SweepMatchesSlowMethod},
        {"Random streams are fixed and separate", RandomStreamsAreFixedAndSeparate},
        {"Aim cone stays inside its angle", AimConeStaysInsideItsAngle},
        {"Hit chance matches theory", HitChanceMatchesTheory},
        {"Cover and allies block shots", CoverAndAlliesBlockShots},
        {"Preview never touches combat", PreviewNeverTouchesCombat},
        {"Accuracy loads from JSON and narrows the cone", AccuracyLoadsAndNarrowsTheCone},
    };

    std::vector<SelfTestResult> results;
    for (const Entry& entry : entries)
    {
        SelfTestResult& result = results.emplace_back();
        result.name = entry.name;
        TestContext context(result.failures);
        entry.run(context);
    }
    return results;
}
}
