#include "DelveCore/CombatAi.h"

#include "DelveCore/AimPreview.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace delve
{
namespace
{
constexpr double kSpotSpacing = 1.0;
constexpr double kDangerWeight = 3.0;       // points per enemy that has a full view of the spot
constexpr double kFinishingBonus = 5.0;     // a fallen enemy deals no more damage
constexpr double kAcceptableAllyRisk = 0.1; // chance per shot
constexpr int kPreviewSamples = 60;

// How much of the target can be seen from a spot, from five quick rays.
double QuickExposure(const CollisionWorld& world, const Vec3& feet, int viewerId, const Creature& target)
{
    const Vec3 eye = feet + Vec3{0.0, 0.0, 1.4};
    const Vec3 toTarget = target.feet - feet;
    const Vec3 forward = NormalizeOr({toTarget.x, toTarget.y, 0.0}, {1.0, 0.0, 0.0});
    const Vec3 side{-forward.y, forward.x, 0.0};
    const double across = target.radius * 0.7;
    const std::array<Vec3, 5> points{Vec3{0.0, 0.0, 0.3}, Vec3{0.0, 0.0, 0.9}, Vec3{0.0, 0.0, 1.5},
        side * across + Vec3{0.0, 0.0, 1.0}, side * -across + Vec3{0.0, 0.0, 1.0}};
    int seen = 0;
    for (const Vec3& point : points)
    {
        const Vec3 offset = target.feet + point - eye;
        const std::optional<SweepHit> hit =
            SweepSphere(world, eye, NormalizeOr(offset, forward), Length(offset) + target.radius, 0.0, viewerId);
        seen += hit && hit->kind == HitKind::Creature && hit->id == target.id ? 1 : 0;
    }
    return seen / static_cast<double>(points.size());
}

// Rough hit chance without firing test shots. Tuned against the hit report.
double QuickHitChance(double exposure, double distance, double coneHalfAngleDegrees)
{
    if (exposure <= 0.0)
    {
        return 0.0;
    }
    const double apparentAngle = std::atan2(0.55 * std::sqrt(exposure), std::max(0.5, distance)) * 180.0 / kPi;
    return std::min(1.0, apparentAngle / std::max(0.01, coneHalfAngleDegrees));
}

double ValueOfDamage(const Unit& target, double damage, double maximumDamage)
{
    const double left = target.health + target.shield;
    const double finishing = maximumDamage >= left ? kFinishingBonus * std::min(1.0, damage / left) : 0.0;
    return std::min(damage, left) + finishing;
}

bool PrefersMelee(const Unit& unit)
{
    double melee = 0.0;
    double ranged = 0.0;
    for (const ActionSpec& action : unit.spec.actions)
    {
        if (action.kind == ActionKind::Melee)
        {
            melee = std::max(melee, action.damage);
        }
        else if (action.kind == ActionKind::Projectile)
        {
            ranged = std::max(ranged, action.damage * action.count);
        }
    }
    return melee >= ranged;
}

// Hitting a carried shield is worth something, but getting around it is worth more.
double MeleeValue(const CombatState& state, const ActionSpec& action, const Creature& attacker, const Unit& target)
{
    switch (CheckMeleeContact(state, attacker, target.body))
    {
    case MeleeContact::Body: return ValueOfDamage(target, action.damage, action.damage);
    case MeleeContact::CarriedShield: return action.damage * 0.4;
    case MeleeContact::Blocked: break;
    }
    return 0.0;
}

// Where a carried shield does the most good: toward shooters with a view, and fighters close enough to charge.
double BestFacing(const CombatState& state, const Unit& unit, const Vec3& feet)
{
    double best = unit.facingDegrees;
    double bestCovered = -1.0;
    for (int i = 0; i < 24; ++i)
    {
        const double facing = i * 15.0;
        double covered = 0.0;
        for (const Unit& other : state.units)
        {
            if (other.team == unit.team || !other.standing)
            {
                continue;
            }
            const double away = DegreesBetween(facing, FacingToward(feet, other.body.feet));
            const double weight = other.challengedBy == unit.id ? 3.0 : 1.0;
            covered += away < 50.0 ? weight * (1.0 - away / 100.0) : 0.0;
        }
        if (covered > bestCovered)
        {
            bestCovered = covered;
            best = facing;
        }
    }
    return best;
}

struct Spot
{
    Vec3 feet;
    double attack = 0.0; // value of the best attack from here, per action
    double danger = 0.0;
    double nearestEnemy = 1e9;
};

// With onlyTarget set, attacks on anyone else are worth nothing.
Spot JudgeSpot(const CombatState& state, const Unit& unit, const Vec3& feet, int onlyTarget = kNoCreature)
{
    Spot spot;
    spot.feet = feet;
    Creature body = unit.body;
    body.feet = feet;
    for (const Unit& other : state.units)
    {
        if (other.team == unit.team || !other.standing)
        {
            continue;
        }
        const double gap = GapBetween(body, other.body);
        const double distance = gap + body.radius + other.body.radius;
        const double exposure = QuickExposure(state.world, feet, unit.id, other.body);
        spot.nearestEnemy = std::min(spot.nearestEnemy, gap);
        spot.danger += PrefersMelee(other) ? (gap < other.spec.moveMeters + 1.0 ? 0.5 : 0.0) : exposure;
        if (onlyTarget != kNoCreature && other.id != onlyTarget)
        {
            continue;
        }
        for (const ActionSpec& action : unit.spec.actions)
        {
            double value = 0.0;
            if (action.kind == ActionKind::Melee && gap <= action.range)
            {
                value = MeleeValue(state, action, body, other);
            }
            else if (action.kind == ActionKind::Projectile && distance <= action.range)
            {
                const double chance =
                    QuickHitChance(exposure, distance, ShotFor(state, unit, action, other.id).coneHalfAngleDegrees);
                value = ValueOfDamage(other, chance * action.damage * action.count, action.damage * action.count);
            }
            spot.attack = std::max(spot.attack, value);
        }
    }
    for (const HazardArea& hazard : state.hazards)
    {
        const bool inside = std::hypot(feet.x - hazard.center.x, feet.y - hazard.center.y) <= hazard.radius;
        spot.danger += inside ? hazard.damage / kDangerWeight : 0.0;
    }
    return spot;
}

std::vector<Vec3> CandidateSpots(const CombatState& state, const Unit& unit, const WalkMap& map)
{
    std::vector<Vec3> spots = map.ReachableSpots(kSpotSpacing);
    spots.push_back(unit.body.feet);
    // Ring each enemy with touching spots, so melee units can find one.
    for (const Unit& other : state.units)
    {
        if (other.team == unit.team || !other.standing)
        {
            continue;
        }
        const double reach = other.body.radius + unit.body.radius + 0.35;
        for (int i = 0; i < 8; ++i)
        {
            const double angle = i * kPi / 4.0;
            const Vec3 spot = other.body.feet + Vec3{std::cos(angle) * reach, std::sin(angle) * reach, 0.0};
            if (map.CanReach(spot))
            {
                spots.push_back(spot);
            }
        }
    }
    return spots;
}

// Moves to where the unit's attacks are worth most, or toward the enemy if nothing is in range.
void MoveToAttack(CombatState& state, Unit& unit, CombatEvents& events)
{
    const WalkMap map(state.world, state.bounds, unit.id, unit.movementLeft);
    const std::vector<Vec3> spots = CandidateSpots(state, unit, map);
    const bool melee = PrefersMelee(unit);
    const Unit* challenger = FindUnit(state, unit.challengedBy);

    // A challenged unit looks for a way to attack its challenger first, and is free only if there is none.
    const bool challenged = challenger != nullptr && challenger->standing;
    for (const int onlyTarget : {challenged ? unit.challengedBy : kNoCreature, kNoCreature})
    {
        double bestScore = -1e9;
        double bestAttack = 0.0;
        Vec3 best = unit.body.feet;
        for (const Vec3& feet : spots)
        {
            const Spot spot = JudgeSpot(state, unit, feet, onlyTarget);
            double score = spot.attack * unit.actionPoints - spot.danger * kDangerWeight * (melee ? 0.3 : 1.0);
            score -= 0.05 * Length(feet - unit.body.feet);
            if (spot.attack <= 0.0)
            {
                score = -100.0 - spot.nearestEnemy; // only better than other spots without an attack
            }
            if (score > bestScore)
            {
                bestScore = score;
                bestAttack = spot.attack;
                best = feet;
            }
        }
        if (bestAttack > 0.0 || onlyTarget == kNoCreature)
        {
            MoveUnit(state, unit.id, best, events, BestFacing(state, unit, best));
            return;
        }
    }
}

void Retreat(CombatState& state, Unit& unit, CombatEvents& events)
{
    if (PrefersMelee(unit) || unit.movementLeft < 1.0)
    {
        return;
    }
    const WalkMap map(state.world, state.bounds, unit.id, unit.movementLeft);
    double bestDanger = JudgeSpot(state, unit, unit.body.feet).danger - 0.3; // a small gain isn't worth moving for
    Vec3 best = unit.body.feet;
    for (const Vec3& feet : map.ReachableSpots(kSpotSpacing))
    {
        const double danger = JudgeSpot(state, unit, feet).danger + 0.01 * Length(feet - unit.body.feet);
        if (danger < bestDanger)
        {
            bestDanger = danger;
            best = feet;
        }
    }
    MoveUnit(state, unit.id, best, events, BestFacing(state, unit, best));
}

struct Choice
{
    double value = 0.0;
    std::size_t action = 0;
    ActionTarget target;
    bool found = false;
};

void Consider(Choice& best, double value, std::size_t action, const ActionTarget& target)
{
    if (value > best.value)
    {
        best = {value, action, target, true};
    }
}

// Skips actions the rules already refused this turn, such as a wall with no room for it.
Choice ChooseAction(const CombatState& state, const Unit& unit, const std::vector<std::size_t>& refused, RandomStream& previewRandom)
{
    Choice best;
    for (std::size_t index = 0; index < unit.spec.actions.size(); ++index)
    {
        if (!CanUseAction(state, unit, index) || std::find(refused.begin(), refused.end(), index) != refused.end())
        {
            continue;
        }
        const ActionSpec& action = unit.spec.actions[index];
        for (const Unit& other : state.units)
        {
            const bool enemy = other.team != unit.team;
            const double gap = GapBetween(unit.body, other.body);
            switch (action.kind)
            {
            case ActionKind::Projectile:
            {
                if (!enemy || !other.standing || gap > action.range || !IsTargetAllowed(state, unit, action, other.id))
                {
                    break;
                }
                const std::optional<AimSolution> aim = FindAimPoint(state.world, unit.id, other.id);
                if (!aim)
                {
                    break;
                }
                AimPreview preview(unit.id, aim->point, ShotFor(state, unit, action, other.id),
                    (static_cast<std::uint64_t>(previewRandom.NextUInt32()) << 32u) | previewRandom.NextUInt32());
                preview.AddSamples(state.world, kPreviewSamples);
                double allyChance = 0.0;
                for (const CreatureHitCount& hit : preview.HitCounts())
                {
                    allyChance += FindUnit(state, hit.creatureId)->team == unit.team ? preview.HitChance(hit.creatureId) : 0.0;
                }
                if (allyChance > kAcceptableAllyRisk)
                {
                    break;
                }
                const double most = action.damage * action.count;
                Consider(best, (ValueOfDamage(other, preview.HitChance(other.id) * most, most) - allyChance * most * 1.5) / action.cost,
                    index, {other.id, aim->point});
                break;
            }
            case ActionKind::Melee:
                if (enemy && other.standing && gap <= action.range && IsTargetAllowed(state, unit, action, other.id))
                {
                    const double value = MeleeValue(state, action, unit.body, other);
                    Consider(best, value > 0.0 ? (value + action.push) / action.cost : 0.0, index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Shield:
                if (!enemy && other.standing && gap <= action.range && other.shield < action.amount * 0.5)
                {
                    const double need = 1.0 - other.health / other.spec.health;
                    Consider(best, action.amount * (0.5 + 0.6 * need) / action.cost, index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Mark:
                if (enemy && other.standing && other.markedBy == kNoCreature && gap > 6.0 && unit.actionPoints > action.cost &&
                    other.health > other.spec.health * 0.4)
                {
                    Consider(best, 7.5 / action.cost, index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::RaiseWall:
                if (enemy && other.standing && !PrefersMelee(other) &&
                    QuickExposure(state.world, unit.body.feet, unit.id, other.body) > 0.5)
                {
                    Consider(best, 5.0 / action.cost, index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Hazard:
            {
                if (!enemy || !other.standing || Length(other.body.feet - unit.body.feet) > action.range)
                {
                    break;
                }
                double value = 0.0;
                for (const Unit& near : state.units)
                {
                    const double away = std::hypot(near.body.feet.x - other.body.feet.x, near.body.feet.y - other.body.feet.y);
                    if (near.standing && away <= action.radius)
                    {
                        value += action.damage * (near.team == unit.team ? -1.5 : 1.0);
                    }
                }
                const bool alreadyBurning = std::any_of(state.hazards.begin(), state.hazards.end(), [&other](const HazardArea& hazard)
                    { return std::hypot(other.body.feet.x - hazard.center.x, other.body.feet.y - hazard.center.y) <= hazard.radius; });
                Consider(best, alreadyBurning ? 0.0 : value / action.cost, index, {other.id, other.body.feet});
                break;
            }
            case ActionKind::Challenge:
            {
                double value = 0.0;
                for (const Unit& near : state.units)
                {
                    const bool reached = near.team != unit.team && near.standing && near.challengedBy == kNoCreature &&
                        GapBetween(unit.body, near.body) <= action.radius;
                    value += reached ? 7.0 : 0.0;
                }
                Consider(best, value / action.cost, index, {unit.id, unit.body.feet});
                break;
            }
            case ActionKind::HelpUp:
                if (!enemy && !other.standing && gap <= action.range)
                {
                    Consider(best, 40.0 / action.cost, index, {other.id, other.body.feet});
                }
                break;
            }
        }
    }
    return best;
}

// Goes to a fallen ally first when one can be reached. Returns whether it is now next to one.
bool MoveToFallenAlly(CombatState& state, Unit& unit, CombatEvents& events)
{
    for (const ActionSpec& action : unit.spec.actions)
    {
        if (action.kind != ActionKind::HelpUp || unit.actionPoints < action.cost)
        {
            continue;
        }
        const WalkMap map(state.world, state.bounds, unit.id, unit.movementLeft);
        for (const Unit& other : state.units)
        {
            if (other.team != unit.team || other.standing || !other.spec.canBeHelpedUp)
            {
                continue;
            }
            if (GapBetween(unit.body, other.body) <= action.range)
            {
                return true;
            }
            const double reach = other.body.radius + unit.body.radius + 0.35;
            for (int i = 0; i < 8; ++i)
            {
                const double angle = i * kPi / 4.0;
                const Vec3 spot = other.body.feet + Vec3{std::cos(angle) * reach, std::sin(angle) * reach, 0.0};
                if (map.CanReach(spot))
                {
                    MoveUnit(state, unit.id, spot, events);
                    return true;
                }
            }
        }
    }
    return false;
}
}

void TakeAiTurn(CombatState& state, int unitId, RandomStream& previewRandom, CombatEvents& events)
{
    const auto isActive = [&state, unitId]
    {
        const Unit* active = FindUnit(state, unitId);
        return active != nullptr && active->standing && WinningTeam(state) == kNoTeam;
    };
    if (!isActive())
    {
        return;
    }
    Unit& unit = *FindUnit(state, unitId);

    std::vector<std::size_t> refused;
    int moves = 0;
    if (!MoveToFallenAlly(state, unit, events))
    {
        MoveToAttack(state, unit, events);
        ++moves;
    }
    while (isActive() && unit.actionPoints > 0)
    {
        const Choice choice = ChooseAction(state, unit, refused, previewRandom);
        if (choice.found)
        {
            if (!UseAction(state, unitId, choice.action, choice.target, events))
            {
                refused.push_back(choice.action);
            }
            continue;
        }
        // Nothing useful from here. Look for a better spot, but not forever.
        if (moves >= 2 || unit.movementLeft < 0.5)
        {
            break;
        }
        MoveToAttack(state, unit, events);
        ++moves;
    }
    if (isActive())
    {
        Retreat(state, unit, events);
    }
    // Attacking may have turned the shield away from the rest. Turn back if there is movement left.
    if (isActive() && unit.carriedShieldHealth > 0.0)
    {
        const double facing = BestFacing(state, unit, unit.body.feet);
        if (DegreesBetween(facing, unit.facingDegrees) > 20.0)
        {
            TurnUnit(state, unitId, facing, events);
        }
    }
}
}
