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
constexpr double kWorthOfACard = 2.0;
constexpr double kWorthOfADaze = 5.0;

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

double ValueOfHit(const Unit& target, const ActionSpec& action, double damage)
{
    const double through = DamageAfterDefenses(target, action, damage);
    return ValueOfDamage(target, through, through);
}

// Free actions still get compared with others, as if they cost very little.
double PriceOf(const ActionSpec& action)
{
    return action.cost > 0 ? action.cost : 0.25;
}

// Damage to expect on the way from here to there: enemies that get to strike, and fire to walk through.
double LeavingCost(const CombatState& state, const Unit& unit, const Vec3& destination)
{
    Creature moved = unit.body;
    moved.feet = destination;
    double cost = 0.0;
    for (const Unit& other : state.units)
    {
        const ActionSpec* swing = other.team != unit.team && !unit.hidden ? OpportunityAttack(other) : nullptr;
        if (swing != nullptr && GapBetween(other.body, unit.body) <= swing->range && GapBetween(other.body, moved) > swing->range)
        {
            cost += swing->damage;
        }
    }
    for (const HazardArea& hazard : state.hazards)
    {
        // How close a straight walk comes to the middle of it.
        const double walkX = destination.x - unit.body.feet.x;
        const double walkY = destination.y - unit.body.feet.y;
        const double toX = hazard.center.x - unit.body.feet.x;
        const double toY = hazard.center.y - unit.body.feet.y;
        const double along = std::clamp((walkX * toX + walkY * toY) / std::max(1e-9, walkX * walkX + walkY * walkY), 0.0, 1.0);
        const bool startsInside = std::hypot(toX, toY) <= hazard.radius;
        cost += !startsInside && std::hypot(walkX * along - toX, walkY * along - toY) <= hazard.radius ? hazard.damage : 0.0;
    }
    return cost;
}

bool PrefersMelee(const Unit& unit)
{
    double melee = 0.0;
    double ranged = 0.0;
    for (const ActionSpec& action : unit.spec.actions)
    {
        if (action.deckSlot >= 0)
        {
            continue; // one card doesn't change how a unit fights
        }
        if (action.kind == ActionKind::Melee)
        {
            melee = std::max(melee, action.damage);
        }
        else if (action.kind == ActionKind::Projectile || action.kind == ActionKind::Mind)
        {
            ranged = std::max(ranged, action.damage * action.count);
        }
    }
    return melee >= ranged;
}

// Hitting a carried shield is worth something, but getting around it is worth more.
double MeleeValue(const CombatState& state, const Unit& unit, const ActionSpec& action, const Creature& attacker, const Unit& target)
{
    double value = 0.0;
    for (const int reachedId : MeleeTargets(state, attacker, action, target.id))
    {
        const Unit& reached = *FindUnit(state, reachedId);
        const double damage = HitDamage(unit, action) * (IsBehind(reached, unit, attacker.feet) ? action.behindScale : 1.0);
        const MeleeContact contact = CheckMeleeContact(state, attacker, reached.body);
        if (contact == MeleeContact::Blocked && reachedId == target.id)
        {
            return 0.0;
        }
        const double worth = contact == MeleeContact::Body ? ValueOfHit(reached, action, damage)
            : contact == MeleeContact::CarriedShield       ? damage * 0.4
                                                           : 0.0;
        value += reached.team == unit.team ? -1.5 * worth : worth;
    }
    return value;
}

// Net value of an explosion, ignoring cover.
double BlastValue(const CombatState& state, const Unit& unit, const Vec3& feet, const ActionSpec& action, const Vec3& center)
{
    const double damage = HitDamage(unit, action);
    const double fragment = action.damage * action.fragmentShare;
    double value = 0.0;
    for (const Unit& other : state.units)
    {
        const Vec3 at = other.id == unit.id ? feet : other.body.feet;
        const double away = std::hypot(at.x - center.x, at.y - center.y) - other.body.radius;
        // Whoever stands near the edge may be missed, or hit by accident.
        const double chance = std::clamp((action.radius + 0.4 - away) / 0.8, 0.0, 1.0);
        if (other.standing && chance > 0.0 && !(action.aroundUser && other.id == unit.id))
        {
            const double through = DamageAfterDefenses(other, action, damage);
            value += ValueOfDamage(other, through * chance, through) * (other.team == unit.team ? -2.0 : 1.0);
        }
        // The share of all directions that a body fills, seen from the middle of the blast.
        if (action.fragments > 0 && other.standing && away > 0.0 && away < kFragmentRange && !(action.aroundUser && other.id == unit.id))
        {
            const double caught = action.fragments * std::asin(other.body.radius / (away + other.body.radius)) / 3.14159265;
            const double each = DamageAfterDefenses(other, action, fragment);
            value += ValueOfDamage(other, each * caught, each * std::ceil(caught)) * (other.team == unit.team ? -2.0 : 1.0);
        }
    }
    return value;
}

// Healing matters most for whoever is about to go down. What is left over gets used after the fight.
double HealValue(const Unit& ally, double amount)
{
    const double share = ally.health / ally.spec.health;
    const double urgency = share < 0.35 ? 2.0 : share < 0.6 ? 1.1 : 0.0;
    return std::min(amount, ally.spec.health - ally.health) * urgency;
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
            if (other.team == unit.team || !IsTargetable(other, unit.team))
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
    double support = 0.0; // value of healing in range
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
        if (other.team == unit.team && other.standing && other.id != unit.id && !other.spec.isConstruct)
        {
            for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
            {
                const ActionSpec& action = unit.spec.actions[i];
                const double reach = action.radius > 0.0 ? action.radius : action.range;
                if (action.kind == ActionKind::Heal && CanUseAction(state, unit, i) && GapBetween(body, other.body) <= reach)
                {
                    spot.support += HealValue(other, action.amount);
                }
            }
        }
        if (!IsTargetable(other, unit.team) || other.team == unit.team)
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
        for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
        {
            const ActionSpec& action = unit.spec.actions[i];
            if (!IsAttack(action.kind) || !CanUseAction(state, unit, i))
            {
                continue;
            }
            double value = 0.0;
            // Charges don't count, or the unit would wait far away and then run off alone.
            if (action.kind == ActionKind::Melee && gap <= action.range)
            {
                value = MeleeValue(state, unit, action, body, other) / PriceOf(action);
            }
            else if (action.kind == ActionKind::Projectile && distance <= action.range)
            {
                const double chance =
                    QuickHitChance(exposure, distance, ShotFor(state, unit, action, other.id).coneHalfAngleDegrees);
                const double most = DamageAfterDefenses(other, action, HitDamage(unit, action)) * action.count;
                value = ValueOfDamage(other, chance * most, most) / PriceOf(action);
            }
            else if (action.kind == ActionKind::Mind && gap <= action.range && exposure > 0.0)
            {
                value = ValueOfHit(other, action, HitDamage(unit, action)) / PriceOf(action);
            }
            else if (action.kind == ActionKind::Blast && distance <= (action.aroundUser ? action.radius : action.range))
            {
                value = BlastValue(state, unit, feet, action, action.aroundUser ? feet : other.body.feet) / PriceOf(action);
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
        if (other.team == unit.team || !IsTargetable(other, unit.team))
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

bool CanAttackFromSomewhere(const CombatState& state, const Unit& unit)
{
    const WalkMap map(state.world, state.bounds, unit.id, unit.movementLeft);
    const std::vector<Vec3> spots = CandidateSpots(state, unit, map);
    return std::any_of(spots.begin(), spots.end(), [&](const Vec3& feet) { return JudgeSpot(state, unit, feet).attack > 0.0; });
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
            double score = spot.attack * unit.actionPoints + spot.support - spot.danger * kDangerWeight * (melee ? 0.3 : 1.0);
            score -= 0.05 * Length(feet - unit.body.feet) + LeavingCost(state, unit, feet);
            if (spot.attack <= 0.0)
            {
                score = spot.support - 100.0 - spot.nearestEnemy; // only better than other spots without an attack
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

// Finds the safest reachable spot far enough from every enemy to hide in.
void MoveToHide(CombatState& state, Unit& unit, const ActionSpec& hide, CombatEvents& events)
{
    const WalkMap map(state.world, state.bounds, unit.id, unit.movementLeft);
    double bestScore = 1e9;
    Vec3 best = unit.body.feet;
    std::vector<Vec3> spots = map.ReachableSpots(kSpotSpacing);
    spots.push_back(unit.body.feet);
    for (const Vec3& feet : spots)
    {
        const Spot spot = JudgeSpot(state, unit, feet);
        const double score = spot.danger + 0.05 * Length(feet - unit.body.feet) + LeavingCost(state, unit, feet) / kDangerWeight;
        if (spot.nearestEnemy >= hide.range + 0.1 && score < bestScore)
        {
            bestScore = score;
            best = feet;
        }
    }
    MoveUnit(state, unit.id, best, events);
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
        const double danger = JudgeSpot(state, unit, feet).danger + 0.01 * Length(feet - unit.body.feet) +
            LeavingCost(state, unit, feet) / kDangerWeight;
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
// Reserved points are kept for hiding at the end of the turn.
Choice ChooseAction(const CombatState& state, const Unit& unit, const std::vector<std::size_t>& refused, int reserved,
    RandomStream& previewRandom)
{
    Choice best;
    for (std::size_t index = 0; index < unit.spec.actions.size(); ++index)
    {
        if (!CanUseAction(state, unit, index) || std::find(refused.begin(), refused.end(), index) != refused.end())
        {
            continue;
        }
        const ActionSpec& action = unit.spec.actions[index];
        // A free attack shouldn't waste the bonus for attacking from hiding.
        if (unit.actionPoints - reserved < action.cost || (unit.hidden && action.cost == 0 && IsAttack(action.kind)))
        {
            continue;
        }
        // A card has to beat the free alternatives by enough to be worth never seeing it again before the next restoration.
        const double keep = action.deckSlot >= 0 ? kWorthOfACard / PriceOf(action) : 0.0;
        const auto consider = [&best, keep](double value, std::size_t choice, const ActionTarget& target)
        { Consider(best, value - keep, choice, target); };
        for (const Unit& other : state.units)
        {
            const bool enemy = other.team != unit.team;
            if (enemy && !IsTargetable(other, unit.team))
            {
                continue;
            }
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
                const double most = DamageAfterDefenses(other, action, HitDamage(unit, action)) * action.count;
                consider((ValueOfDamage(other, preview.HitChance(other.id) * most, most) - allyChance * most * 1.5) / PriceOf(action),
                    index, {other.id, aim->point});
                break;
            }
            case ActionKind::Melee:
                if (enemy && other.standing && gap <= action.range + action.charge && IsTargetAllowed(state, unit, action, other.id))
                {
                    Creature striker = unit.body;
                    if (gap > action.range)
                    {
                        // Not away from someone it is already holding up.
                        const bool isBusy = std::any_of(state.units.begin(), state.units.end(), [&](const Unit& near)
                            { return near.team != unit.team && near.standing && GapBetween(unit.body, near.body) <= action.range; });
                        const std::optional<Vec3> spot = isBusy ? std::nullopt : FindChargeSpot(state, unit, action, other);
                        if (!spot)
                        {
                            break;
                        }
                        striker.feet = *spot;
                    }
                    const double value = MeleeValue(state, unit, action, striker, other);
                    consider(value > 0.0 ? (value + action.push + action.dazes * kWorthOfADaze) / PriceOf(action) : 0.0, index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Shield:
                if (action.radius > 0.0)
                {
                    if (other.id == unit.id)
                    {
                        double value = 0.0;
                        for (const Unit& ally : state.units)
                        {
                            const bool reached = ally.team == unit.team && ally.standing && !ally.spec.isConstruct && ally.shield < action.amount * 0.5 &&
                                (ally.id == unit.id || GapBetween(unit.body, ally.body) <= action.radius);
                            value += reached ? action.amount * 0.7 + action.alsoEmpowers * 0.7 : 0.0;
                        }
                        consider(value / PriceOf(action), index, {unit.id, unit.body.feet});
                    }
                }
                else if (!enemy && other.standing && !other.spec.isConstruct && (gap <= action.range || other.id == unit.id) &&
                    other.shield < action.amount * 0.5)
                {
                    const double need = 1.0 - other.health / other.spec.health;
                    consider(action.amount * (0.5 + 0.6 * need) / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Mark:
                if (enemy && other.standing && other.markedBy == kNoCreature && gap > 6.0 && unit.actionPoints > action.cost &&
                    other.health > other.spec.health * 0.4)
                {
                    // Best on someone the party can actually shoot at.
                    const double open = QuickExposure(state.world, unit.body.feet, unit.id, other.body);
                    consider((7.5 + 40.0 * (action.exposeScale - 1.0)) * (0.5 + 0.5 * open) / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Analyze:
                if (enemy && other.standing && gap <= action.range && other.analyzed <= 0.0 && unit.actionPoints > action.cost)
                {
                    // Worth about one good attack, from whoever goes next.
                    consider(action.amount * std::min(14.0, other.health) / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::RaiseWall:
                if (enemy && other.standing && !PrefersMelee(other) &&
                    QuickExposure(state.world, unit.body.feet, unit.id, other.body) > 0.5)
                {
                    consider(5.0 / PriceOf(action), index, {other.id, other.body.feet});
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
                consider(alreadyBurning ? 0.0 : value / PriceOf(action), index, {other.id, other.body.feet});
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
                value += value > 0.0 ? action.amount * 0.7 : 0.0; // its shield will be needed
                consider(value / PriceOf(action), index, {unit.id, unit.body.feet});
                break;
            }
            case ActionKind::HelpUp:
                if (!enemy && !other.standing && other.spec.canBeHelpedUp && gap <= action.range)
                {
                    consider(40.0 / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Mind:
                if (action.everyoneSeen)
                {
                    if (other.id == unit.id)
                    {
                        double value = 0.0;
                        for (const Unit& seen : state.units)
                        {
                            const bool counts = seen.team != unit.team && IsTargetable(seen, unit.team) && GapBetween(unit.body, seen.body) <= action.range &&
                                FindAimPoint(state.world, unit.id, seen.id).has_value();
                            const double hinder = action.dazes > 0 && !seen.wasDazed ? kWorthOfADaze : action.aimPenalty > 1.0 ? 3.0 : 0.0;
                            value += counts ? ValueOfHit(seen, action, HitDamage(unit, action)) + hinder : 0.0;
                        }
                        consider(value / PriceOf(action), index, {unit.id, unit.body.feet});
                    }
                }
                else if (enemy && gap <= action.range && IsTargetAllowed(state, unit, action, other.id) &&
                    FindAimPoint(state.world, unit.id, other.id))
                {
                    const double hinder = other.hinderedBy == kNoCreature && action.aimPenalty > 1.0 ? 3.0 : 0.0;
                    const double turned = action.turnsTarget ? 8.0 : 0.0;
                    consider((ValueOfHit(other, action, HitDamage(unit, action)) + hinder + turned) / PriceOf(action), index,
                        {other.id, other.body.feet});
                }
                break;
            case ActionKind::Blast:
                if (action.aroundUser)
                {
                    if (other.id == unit.id)
                    {
                        consider(BlastValue(state, unit, unit.body.feet, action, unit.body.feet) / PriceOf(action), index, {unit.id, unit.body.feet});
                    }
                }
                else if (enemy && Length(other.body.feet - unit.body.feet) <= action.range && IsTargetAllowed(state, unit, action, other.id))
                {
                    const Unit* summon = action.shattersSummon ? StandingSummon(state, unit.id) : nullptr;
                    const double second = summon != nullptr ? BlastValue(state, unit, unit.body.feet, action, summon->body.feet) : 0.0;
                    // Try the target itself, and the middle between it and each other enemy.
                    for (const Unit& near : state.units)
                    {
                        const Vec3 center = (other.body.feet + near.body.feet) * 0.5;
                        if (near.team == other.team && near.standing && Length(center - unit.body.feet) <= action.range)
                        {
                            consider((BlastValue(state, unit, unit.body.feet, action, center) + second) / PriceOf(action), index, {other.id, center});
                        }
                    }
                }
                break;
            case ActionKind::Shove:
                if (enemy && gap <= action.range && IsTargetAllowed(state, unit, action, other.id))
                {
                    const Vec3 offset = other.body.feet - unit.body.feet;
                    const Vec3 direction = NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0});
                    const bool stopped = SweepSphere(state.world, other.body.feet + Vec3{0.0, 0.0, 0.75}, direction, action.push,
                        other.body.radius * 0.9, other.id).has_value();
                    const bool threatens = PrefersMelee(other) && std::any_of(state.units.begin(), state.units.end(), [&](const Unit& ally)
                        { return ally.team == unit.team && ally.standing && GapBetween(ally.body, other.body) < 2.0; });
                    const double damage = HitDamage(unit, action) + (stopped ? 4.0 : 0.0);
                    consider((ValueOfDamage(other, damage, damage) + (threatens ? 2.0 : 0.0)) / PriceOf(action), index,
                        {other.id, other.body.feet});
                }
                break;
            case ActionKind::Heal:
                if (!enemy && other.id == unit.id && action.radius > 0.0)
                {
                    double value = 0.0;
                    for (const Unit& ally : state.units)
                    {
                        const bool reached = ally.team == unit.team && ally.standing && !ally.spec.isConstruct &&
                            (ally.id == unit.id || GapBetween(unit.body, ally.body) <= action.radius);
                        value += reached ? HealValue(ally, action.amount * (1.0 + 0.6 * action.repeats)) : 0.0;
                    }
                    consider(value / PriceOf(action), index, {unit.id, unit.body.feet});
                }
                else if (!enemy && action.radius <= 0.0 && other.standing && !other.spec.isConstruct &&
                    (other.id == unit.id || gap <= action.range))
                {
                    consider(HealValue(other, action.amount) / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Empower:
                if (!enemy && other.standing && !other.spec.isConstruct && other.bonusDamage <= 0.0 &&
                    (other.id == unit.id || gap <= action.range) && (other.id != unit.id || unit.actionPoints > action.cost))
                {
                    // An ally may not get to attack, and may miss.
                    consider(action.amount * 0.75 / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Rush:
                if (other.id == unit.id && unit.actionPoints > action.cost && unit.bonusDamage <= 0.0)
                {
                    consider(action.damage * 0.9 / PriceOf(action), index, {unit.id, unit.body.feet});
                }
                break;
            case ActionKind::Suppress:
                if (enemy && Length(other.body.feet - unit.body.feet) <= action.range)
                {
                    double value = 0.0;
                    for (const Unit& near : state.units)
                    {
                        const bool reached = near.team != unit.team && near.standing && near.hinderedBy == kNoCreature &&
                            std::hypot(near.body.feet.x - other.body.feet.x, near.body.feet.y - other.body.feet.y) <= action.radius;
                        value += reached ? 4.0 + (action.drawsFire && near.challengedBy == kNoCreature ? 3.0 : 0.0) : 0.0;
                    }
                    consider(value / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Sanctuary:
                if (other.id == unit.id)
                {
                    double value = 0.0;
                    for (const Unit& ally : state.units)
                    {
                        value += ally.team == unit.team && ally.standing && Length(ally.body.feet - unit.body.feet) <= action.radius
                            ? action.amount * 1.5
                            : 0.0;
                    }
                    consider(value / PriceOf(action), index, {unit.id, unit.body.feet});
                }
                break;
            case ActionKind::Catalyze:
                if (enemy && gap <= action.range && !other.lingering.empty())
                {
                    double total = 0.0;
                    for (const LingeringDamage& effect : other.lingering)
                    {
                        total += effect.damage * (action.amount > 0.0 ? action.amount : 1.0);
                    }
                    consider(ValueOfDamage(other, total, total) / PriceOf(action), index, {other.id, other.body.feet});
                }
                break;
            case ActionKind::Summon:
                if (other.summonerId == unit.id && other.spec.id == action.summons && !other.standing)
                {
                    // Somewhere the enemy can be seen from, and out of the party's own way.
                    double bestView = 0.0;
                    Vec3 bestSpot;
                    for (const double out : {1.5, 3.0, 5.0})
                    {
                        for (int i = 0; i < 12 && out <= action.range; ++i)
                        {
                            Creature body = other.body;
                            const double angle = i * kPi / 6.0;
                            body.feet = unit.body.feet + Vec3{std::cos(angle) * out, std::sin(angle) * out, 0.0};
                            if (!IsStandingRoom(state, body))
                            {
                                continue;
                            }
                            double view = 0.0;
                            for (const Unit& seen : state.units)
                            {
                                const bool counts = seen.team != unit.team && seen.standing;
                                view += counts ? QuickExposure(state.world, body.feet, body.id, seen.body) : 0.0;
                            }
                            if (view > bestView)
                            {
                                bestView = view;
                                bestSpot = body.feet;
                            }
                        }
                    }
                    consider(bestView > 0.0 ? 14.0 / PriceOf(action) : 0.0, index, {other.id, bestSpot});
                }
                break;
            case ActionKind::Hide:
                break; // the end of the turn takes care of it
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
    std::optional<std::size_t> hide;
    for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
    {
        hide = unit.spec.actions[i].kind == ActionKind::Hide && CanUseAction(state, unit, i) ? i : hide;
        if (unit.spec.actions[i].kind == ActionKind::Rush && CanUseAction(state, unit, i) && !CanAttackFromSomewhere(state, unit))
        {
            UseAction(state, unitId, i, {unitId, unit.body.feet}, events);
        }
    }
    int reserved = hide ? unit.spec.actions[*hide].cost : 0;
    if (!MoveToFallenAlly(state, unit, events))
    {
        MoveToAttack(state, unit, events);
        ++moves;
    }
    const auto hasFreeAction = [&]
    {
        for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
        {
            if (unit.spec.actions[i].cost == 0 && CanUseAction(state, unit, i) &&
                std::find(refused.begin(), refused.end(), i) == refused.end())
            {
                return true;
            }
        }
        return false;
    };
    while (isActive() && (unit.actionPoints > 0 || hasFreeAction()))
    {
        if (reserved > 0 && unit.actionPoints <= reserved)
        {
            // Anything free comes first.
            const Choice spare = ChooseAction(state, unit, refused, reserved, previewRandom);
            if (spare.found)
            {
                if (!UseAction(state, unitId, spare.action, spare.target, events))
                {
                    refused.push_back(spare.action);
                }
                continue;
            }
            MoveToHide(state, unit, unit.spec.actions[*hide], events);
            if (!isActive() || UseAction(state, unitId, *hide, {unitId, unit.body.feet}, events))
            {
                return;
            }
            reserved = 0; // no way to hide, so fight on
        }
        const Choice choice = ChooseAction(state, unit, refused, reserved, previewRandom);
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
            if (reserved == 0)
            {
                break;
            }
            MoveToHide(state, unit, unit.spec.actions[*hide], events);
            if (isActive())
            {
                UseAction(state, unitId, *hide, {unitId, unit.body.feet}, events);
            }
            return;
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
