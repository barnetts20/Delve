#include "DelveCore/Combat.h"

#include <algorithm>
#include <cmath>

namespace delve
{
namespace
{
constexpr double kMarkedConeScale = 0.5;
constexpr double kPushCollisionDamage = 4.0;
constexpr double kArmorAlwaysLetsThrough = 0.25;
constexpr double kBashingVsCarriedShield = 1.5;
constexpr int kFirstCarriedShieldId = 5000;
constexpr double kNoticeDistance = 1.5;       // walking this close to someone hidden reveals them
constexpr double kMostExposureInCover = 0.7;  // how much an enemy may see of someone hiding in cover
constexpr double kHealthAfterFight = 0.1;     // for anyone still down when the fight is won

// Puts the unit's carried shield where its facing says, or removes it.
// It covers from the shins to the chin, so feet and head still show.
void PlaceCarriedShield(CombatState& state, const Unit& unit)
{
    const int shieldId = kFirstCarriedShieldId + unit.id;
    std::erase_if(state.world.obstacles, [shieldId](const Obstacle& obstacle) { return obstacle.id == shieldId; });
    if (!unit.standing || unit.carriedShieldHealth <= 0.0)
    {
        return;
    }
    const double yaw = DegreesToRadians(unit.facingDegrees);
    const Vec3 forward{std::cos(yaw), std::sin(yaw), 0.0};
    Obstacle shield;
    shield.id = shieldId;
    shield.center = unit.body.feet + forward * (unit.body.radius + 0.1) + Vec3{0.0, 0.0, 0.95};
    shield.halfSize = {0.04, 0.42, 0.6};
    shield.yawDegrees = unit.facingDegrees;
    shield.ownerId = unit.id;
    state.world.obstacles.push_back(shield);
}

void Face(CombatState& state, Unit& unit, double facingDegrees)
{
    unit.facingDegrees = facingDegrees;
    PlaceCarriedShield(state, unit);
}

void HitCarriedShield(CombatState& state, int shieldId, int sourceId, double damage, CombatEvents& events)
{
    Unit* owner = FindUnit(state, shieldId - kFirstCarriedShieldId);
    if (owner == nullptr || owner->carriedShieldHealth <= 0.0)
    {
        return;
    }
    const double taken = std::min(damage, owner->carriedShieldHealth);
    owner->carriedShieldHealth -= taken;
    events.push_back({CombatEventType::CarriedShieldHit, sourceId, owner->id, owner->body.feet, owner->body.feet, taken});
    if (owner->carriedShieldHealth <= 1e-9)
    {
        owner->carriedShieldHealth = 0.0;
        PlaceCarriedShield(state, *owner);
        events.push_back({CombatEventType::CarriedShieldBroken, sourceId, owner->id, owner->body.feet, owner->body.feet, 0.0});
    }
}

Creature* FindBody(CombatState& state, int unitId)
{
    for (Creature& creature : state.world.creatures)
    {
        if (creature.id == unitId)
        {
            return &creature;
        }
    }
    return nullptr;
}

void SetFeet(CombatState& state, Unit& unit, const Vec3& feet)
{
    unit.body.feet = feet;
    if (Creature* body = FindBody(state, unit.id))
    {
        body->feet = feet;
    }
    PlaceCarriedShield(state, unit);
}

void Reveal(Unit& unit, CombatEvents& events)
{
    if (unit.hidden)
    {
        unit.hidden = false;
        unit.ambushScale = 1.0;
        events.push_back({CombatEventType::Revealed, unit.id, unit.id, unit.body.feet, unit.body.feet, 0.0});
    }
}

void TakeDown(CombatState& state, Unit& unit, int sourceId, CombatEvents& events)
{
    unit.health = 0.0;
    unit.shield = 0.0;
    unit.standing = false;
    unit.markedBy = kNoCreature;
    unit.challengedBy = kNoCreature;
    unit.hidden = false;
    unit.ambushScale = 1.0;
    unit.bonusDamage = 0.0;
    unit.lingering.clear();
    PlaceCarriedShield(state, unit);
    std::erase_if(state.world.creatures, [&unit](const Creature& creature) { return creature.id == unit.id; });
    events.push_back({unit.spec.canBeHelpedUp ? CombatEventType::Downed : CombatEventType::Died, sourceId, unit.id,
        unit.body.feet, unit.body.feet, 0.0});
}

// Armor only counts against hits, not against fire or falling into something.
// Returns the health lost.
double LoseHealth(CombatState& state, Unit& target, int sourceId, double damage, double armor, CombatEvents& events,
    double absorbedShare = 1.0)
{
    if (!target.standing || damage <= 0.0)
    {
        return 0.0;
    }
    Reveal(target, events);
    // With a share of a half, every point of damage uses up two points of shield.
    const double absorbed = std::min(target.shield * absorbedShare, damage);
    target.shield -= absorbedShare > 0.0 ? absorbed / absorbedShare : 0.0;
    const double past = damage - absorbed;
    const double lost = std::min(target.health, std::max(past - armor, past * kArmorAlwaysLetsThrough));
    target.health -= lost;
    events.push_back({CombatEventType::Damaged, sourceId, target.id, target.body.feet, target.body.feet, lost});
    if (target.health <= 1e-9)
    {
        TakeDown(state, target, sourceId, events);
    }
    return lost;
}

// The most this unit could take off a hit on the target right now.
double BestReduction(const Unit& reactor, const Unit& target, bool isProjectile)
{
    if (!reactor.standing || !reactor.reactionReady || reactor.team != target.team)
    {
        return 0.0;
    }
    const bool isSelf = reactor.id == target.id;
    double best = 0.0;
    for (const ReactionSpec& reaction : reactor.spec.reactions)
    {
        bool applies = false;
        switch (reaction.kind)
        {
        case ReactionKind::None:
        case ReactionKind::Opportunity: break;
        case ReactionKind::Self: applies = isSelf; break;
        case ReactionKind::SelfProjectile: applies = isSelf && isProjectile; break;
        case ReactionKind::Block: applies = isSelf && reactor.carriedShieldHealth > 0.0; break;
        case ReactionKind::SelfOrAlly:
            applies = isSelf || (!target.spec.isConstruct && GapBetween(reactor.body, target.body) <= reaction.range);
            break;
        }
        best = applies ? std::max(best, reaction.reduction) : best;
    }
    return best;
}

// Reactions are automatic for now: the target's own first, then a nearby ally's.
// Returns the health lost.
double TakeHit(CombatState& state, Unit& target, int sourceId, const ActionSpec& action, double damage, CombatEvents& events)
{
    double sheltered = 0.0; // sanctuaries don't add up
    for (const SanctuaryArea& area : state.sanctuaries)
    {
        if (area.team == target.team && std::hypot(target.body.feet.x - area.center.x, target.body.feet.y - area.center.y) <= area.radius)
        {
            sheltered = std::max(sheltered, area.reduction);
        }
    }
    damage = std::max(0.0, damage - sheltered * action.absorbedShare);

    const bool isProjectile = action.kind == ActionKind::Projectile || action.kind == ActionKind::Blast;
    Unit* reactor = BestReduction(target, target, isProjectile) > 0.0 ? &target : nullptr;
    for (Unit& unit : state.units)
    {
        if (reactor == nullptr && BestReduction(unit, target, isProjectile) > 0.0)
        {
            reactor = &unit;
        }
    }
    if (reactor != nullptr && damage > 0.0)
    {
        const double reduced = std::min(damage, BestReduction(*reactor, target, isProjectile) * action.absorbedShare);
        reactor->reactionReady = false;
        damage -= reduced;
        events.push_back({CombatEventType::Reacted, reactor->id, target.id, reactor->body.feet, target.body.feet, reduced});
    }
    const bool isMind = action.kind == ActionKind::Mind;
    return LoseHealth(state, target, sourceId, damage, isMind || action.ignoresArmor ? 0.0 : target.spec.armor * action.absorbedShare, events,
        isMind ? 0.0 : action.absorbedShare);
}

void Hinder(Unit& target, int sourceId, double aimPenalty, double moveScale, CombatEvents& events)
{
    target.hinderedBy = sourceId;
    target.aimPenalty = std::max(target.aimPenalty, aimPenalty);
    target.moveScale = std::min(target.moveScale, moveScale);
    events.push_back({CombatEventType::Hindered, sourceId, target.id, target.body.feet, target.body.feet, aimPenalty});
}

// One hit of an attack, with whatever it leaves behind on a target it hurt.
void Strike(CombatState& state, Unit& target, int sourceId, const ActionSpec& action, double damage, CombatEvents& events)
{
    const double lost = TakeHit(state, target, sourceId, action, damage, events);
    if (lost <= 0.0 || !target.standing)
    {
        return;
    }
    if (action.lingerShare > 0.0 && action.lingerTurns > 0)
    {
        const double perTurn = lost * action.lingerShare / action.lingerTurns;
        target.lingering.push_back({sourceId, perTurn, action.lingerTurns});
        events.push_back({CombatEventType::Lingering, sourceId, target.id, target.body.feet, target.body.feet, perTurn});
    }
    if (action.aimPenalty > 1.0 || action.moveScale < 1.0)
    {
        Hinder(target, sourceId, action.aimPenalty, action.moveScale, events);
    }
}

void EndAttack(Unit& attacker, CombatEvents& events)
{
    attacker.bonusDamage = 0.0;
    Reveal(attacker, events);
}

void Push(CombatState& state, Unit& target, int sourceId, const Vec3& direction, double meters, CombatEvents& events)
{
    if (!target.standing || meters <= 0.0)
    {
        return;
    }
    // Slide a slightly smaller ball at waist height, so it doesn't catch on what it already touches.
    const Vec3 waist = target.body.feet + Vec3{0.0, 0.0, 0.75};
    const std::optional<SweepHit> hit =
        SweepSphere(state.world, waist, direction, meters, target.body.radius * 0.9, target.id);
    const double moved = hit ? std::max(0.0, hit->distance - 0.05) : meters;
    const Vec3 from = target.body.feet;
    SetFeet(state, target, from + direction * moved);
    const double damage = hit ? kPushCollisionDamage : 0.0;
    events.push_back({CombatEventType::Pushed, sourceId, target.id, from, target.body.feet, damage});
    LoseHealth(state, target, sourceId, damage, 0.0, events);
}

void SwingAt(CombatState& state, Unit& attacker, const ActionSpec& action, int targetId, CombatEvents& events)
{
    attacker.streak = attacker.streakTarget == targetId ? attacker.streak + 1 : 0;
    attacker.streakTarget = targetId;
    const double base = HitDamage(attacker, action) * (1.0 + action.streakShare * attacker.streak);
    for (const int reachedId : MeleeTargets(state, attacker.body, action, targetId))
    {
        Unit& struck = *FindUnit(state, reachedId);
        const MeleeContact contact = CheckMeleeContact(state, attacker.body, struck.body);
        if (contact == MeleeContact::CarriedShield)
        {
            HitCarriedShield(state, kFirstCarriedShieldId + struck.id, attacker.id, base * kBashingVsCarriedShield, events);
        }
        if (contact != MeleeContact::Body || !struck.standing)
        {
            continue;
        }
        const double damage = base * (IsBehind(struck, attacker.body.feet) ? action.behindScale : 1.0);
        const Vec3 offset = struck.body.feet - attacker.body.feet;
        const Vec3 direction = NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0});
        events.push_back({CombatEventType::CreatureHit, attacker.id, struck.id, attacker.body.feet, struck.body.feet, damage});
        Strike(state, struck, attacker.id, action, damage, events);
        Push(state, struck, attacker.id, direction, action.push, events);
    }
}

bool IsInside(const HazardArea& hazard, const Vec3& point)
{
    return std::hypot(point.x - hazard.center.x, point.y - hazard.center.y) <= hazard.radius;
}

bool CrossesHazard(const HazardArea& hazard, const std::vector<Vec3>& points)
{
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        const Vec3 along = points[i + 1] - points[i];
        const double lengthSquared = Dot(along, along);
        const Vec3 toCenter = hazard.center - points[i];
        const double t = lengthSquared > 0.0 ? std::clamp(Dot(toCenter, along) / lengthSquared, 0.0, 1.0) : 0.0;
        if (IsInside(hazard, points[i] + along * t))
        {
            return true;
        }
    }
    return false;
}

void EndEffectsOwnedBy(CombatState& state, int ownerId, CombatEvents& events)
{
    for (const RaisedWall& wall : state.walls)
    {
        if (wall.ownerId == ownerId)
        {
            std::erase_if(state.world.obstacles, [&wall](const Obstacle& obstacle) { return obstacle.id == wall.obstacleId; });
            events.push_back({CombatEventType::WallLowered, ownerId, wall.obstacleId, {}, {}, 0.0});
        }
    }
    std::erase_if(state.walls, [ownerId](const RaisedWall& wall) { return wall.ownerId == ownerId; });

    for (HazardArea& hazard : state.hazards)
    {
        if (hazard.ownerId == ownerId && --hazard.roundsLeft <= 0)
        {
            events.push_back({CombatEventType::HazardEnded, ownerId, kNoCreature, hazard.center, hazard.center, 0.0});
        }
    }
    std::erase_if(state.hazards, [](const HazardArea& hazard) { return hazard.roundsLeft <= 0; });

    std::erase_if(state.sanctuaries, [ownerId](const SanctuaryArea& area) { return area.ownerId == ownerId; });

    for (Unit& unit : state.units)
    {
        if (unit.markedBy == ownerId)
        {
            unit.markedBy = kNoCreature;
        }
        if (unit.challengedBy == ownerId)
        {
            unit.challengedBy = kNoCreature;
        }
        if (unit.hinderedBy == ownerId)
        {
            unit.hinderedBy = kNoCreature;
            unit.aimPenalty = 1.0;
            unit.moveScale = 1.0;
        }
    }
}

struct Departure
{
    int watcherId = kNoCreature;
    double distance = 0.0; // along the path, at the last point still within reach
};

std::vector<Vec3> CutPath(const std::vector<Vec3>& points, double distance)
{
    std::vector<Vec3> cut{points.front()};
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        const double length = Length(points[i + 1] - points[i]);
        if (distance <= length)
        {
            cut.push_back(length > 0.0 ? points[i] + (points[i + 1] - points[i]) * (distance / length) : points[i]);
            break;
        }
        distance -= length;
        cut.push_back(points[i + 1]);
    }
    return cut;
}

// The rest of a path, after walking some of it.
std::vector<Vec3> RestOfPath(const std::vector<Vec3>& points, double walked)
{
    std::vector<Vec3> rest{CutPath(points, walked).back()};
    double reached = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        reached += Length(points[i + 1] - points[i]);
        if (reached > walked + 1e-9)
        {
            rest.push_back(points[i + 1]);
        }
    }
    return rest;
}

// Where a path takes the mover out of reach of enemies that would strike at it, in order.
std::vector<Departure> FindDepartures(const CombatState& state, const Unit& mover, const std::vector<Vec3>& points)
{
    constexpr double kStep = 0.1;
    std::vector<Departure> found;
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        total += Length(points[i + 1] - points[i]);
    }
    for (const Unit& watcher : state.units)
    {
        const ActionSpec* swing = watcher.team != mover.team && !mover.hidden ? OpportunityAttack(watcher) : nullptr;
        if (swing == nullptr)
        {
            continue;
        }
        double lastInReach = -1.0;
        const int steps = static_cast<int>(std::ceil(total / kStep));
        for (int i = 0; i <= steps; ++i)
        {
            const double distance = std::min(total, i * kStep);
            Creature body = mover.body;
            body.feet = CutPath(points, distance).back();
            const bool inReach = GapBetween(watcher.body, body) <= swing->range;
            if (inReach)
            {
                lastInReach = distance;
            }
            else if (lastInReach >= 0.0)
            {
                found.push_back({watcher.id, lastInReach});
                break;
            }
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Departure& a, const Departure& b) { return a.distance < b.distance; });
    return found;
}

void WalkAlong(CombatState& state, Unit& unit, const std::vector<Vec3>& points, CombatEvents& events)
{
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        total += Length(points[i + 1] - points[i]);
    }
    const Vec3 from = unit.body.feet;
    SetFeet(state, unit, points.back());
    events.push_back({CombatEventType::Moved, unit.id, unit.id, from, points.back(), total, points});
}

bool IsHelpSpotFree(const CombatState& state, const Unit& downed)
{
    return std::none_of(state.world.creatures.begin(), state.world.creatures.end(),
        [&downed](const Creature& other) { return GapBetween(other, downed.body) < 0.0; });
}

double Restore(Unit& target, int sourceId, double amount, CombatEvents& events)
{
    const double gained = std::min(amount, target.spec.health - target.health);
    if (gained > 0.0)
    {
        target.health += gained;
        events.push_back({CombatEventType::Healed, sourceId, target.id, target.body.feet, target.body.feet, gained});
    }
    return std::max(0.0, gained);
}

// A lobbed shot scatters like any other: the further it flies, the further off it can land.
Vec3 ScatterLanding(CombatState& state, const Unit& thrower, const ActionSpec& action, const Vec3& point)
{
    const double spread = DegreesToRadians(ShotFor(state, thrower, action, kNoCreature).coneHalfAngleDegrees) * state.random.NextUnit();
    const double heading = 2.0 * kPi * state.random.NextUnit();
    const double off = std::tan(spread) * Length(point - thrower.body.feet);
    return point + Vec3{std::cos(heading) * off, std::sin(heading) * off, 0.0};
}

void Explode(CombatState& state, int sourceId, const ActionSpec& action, const Vec3& center, double damage, CombatEvents& events)
{
    events.push_back({CombatEventType::Exploded, sourceId, kNoCreature, center, center, action.radius});
    // Cover stops a blast, but bodies don't shelter each other.
    CollisionWorld cover;
    cover.obstacles = state.world.obstacles;
    const Vec3 origin = center + Vec3{0.0, 0.0, 0.5};
    for (Unit& unit : state.units)
    {
        const double away = std::hypot(unit.body.feet.x - center.x, unit.body.feet.y - center.y) - unit.body.radius;
        if (!unit.standing || away > action.radius)
        {
            continue;
        }
        const Vec3 offset = unit.body.feet + Vec3{0.0, 0.0, 1.0} - origin;
        const std::optional<SweepHit> blocked = SweepSphere(cover, origin, NormalizeOr(offset, {0.0, 0.0, 1.0}), Length(offset), 0.0);
        if (blocked)
        {
            HitCarriedShield(state, blocked->id, sourceId, damage, events);
            continue;
        }
        events.push_back({CombatEventType::CreatureHit, sourceId, unit.id, center, unit.body.feet, damage});
        Strike(state, unit, sourceId, action, damage, events);
    }
}
}

bool IsAttack(ActionKind kind)
{
    return kind == ActionKind::Projectile || kind == ActionKind::Melee || kind == ActionKind::Mind || kind == ActionKind::Blast ||
        kind == ActionKind::Shove;
}

bool IsTargetable(const Unit& target, int byTeam)
{
    return target.standing && !(target.hidden && target.team != byTeam);
}

double HitDamage(const Unit& attacker, const ActionSpec& action)
{
    return action.damage * attacker.ambushScale + attacker.bonusDamage / action.count;
}

const ActionSpec* OpportunityAttack(const Unit& unit)
{
    const bool watches = std::any_of(unit.spec.reactions.begin(), unit.spec.reactions.end(),
        [](const ReactionSpec& reaction) { return reaction.kind == ReactionKind::Opportunity; });
    if (!unit.standing || !unit.reactionReady || !watches)
    {
        return nullptr;
    }
    const auto swing = std::find_if(unit.spec.actions.begin(), unit.spec.actions.end(),
        [](const ActionSpec& action) { return action.kind == ActionKind::Melee && action.cost == 1; });
    return swing != unit.spec.actions.end() ? &*swing : nullptr;
}

bool IsBehind(const Unit& target, const Vec3& attackerFeet)
{
    return DegreesBetween(target.facingDegrees, FacingToward(target.body.feet, attackerFeet)) > 110.0;
}

std::vector<int> MeleeTargets(const CombatState& state, const Creature& attacker, const ActionSpec& action, int targetId)
{
    std::vector<int> reached{targetId};
    const Unit* target = FindUnit(state, targetId);
    if (target == nullptr || action.arcDegrees <= 0.0)
    {
        return reached;
    }
    const double middle = FacingToward(attacker.feet, target->body.feet);
    for (const Unit& other : state.units)
    {
        if (other.standing && other.id != targetId && other.id != attacker.id && GapBetween(attacker, other.body) <= action.range &&
            DegreesBetween(middle, FacingToward(attacker.feet, other.body.feet)) <= action.arcDegrees * 0.5)
        {
            reached.push_back(other.id);
        }
    }
    return reached;
}

bool IsStandingRoom(const CombatState& state, const Creature& body)
{
    const WalkBounds& room = state.bounds;
    if (body.feet.x < room.minX + body.radius || body.feet.x > room.maxX - body.radius || body.feet.y < room.minY + body.radius ||
        body.feet.y > room.maxY - body.radius)
    {
        return false;
    }
    // Start above the floor and check the full height for anything in the way.
    const Vec3 low = body.feet + Vec3{0.0, 0.0, body.radius + 0.05};
    return !SweepSphere(state.world, low, {0.0, 0.0, 1.0}, std::max(0.0, body.height - 2.0 * body.radius), body.radius, body.id);
}

void EndCombat(CombatState& state, CombatEvents& events)
{
    for (Unit& unit : state.units)
    {
        if (!unit.standing && unit.spec.canBeHelpedUp)
        {
            unit.standing = true;
            unit.health = unit.spec.health * kHealthAfterFight;
            events.push_back({CombatEventType::HelpedUp, unit.id, unit.id, unit.body.feet, unit.body.feet, unit.health});
        }
    }
    for (Unit& healer : state.units)
    {
        for (std::size_t i = 0; i < healer.spec.actions.size(); ++i)
        {
            const ActionSpec& action = healer.spec.actions[i];
            if (action.kind != ActionKind::Heal || !healer.standing)
            {
                continue;
            }
            for (; healer.usesSpent[i] < action.usesPerFight; ++healer.usesSpent[i])
            {
                Unit* neediest = nullptr;
                for (Unit& ally : state.units)
                {
                    if (!ally.standing || ally.team != healer.team || ally.spec.isConstruct)
                    {
                        continue;
                    }
                    if (action.radius > 0.0)
                    {
                        Restore(ally, healer.id, action.amount, events);
                    }
                    else if (neediest == nullptr || ally.health / ally.spec.health < neediest->health / neediest->spec.health)
                    {
                        neediest = &ally;
                    }
                }
                if (neediest != nullptr)
                {
                    Restore(*neediest, healer.id, action.amount, events);
                }
            }
        }
    }
}

double FacingToward(const Vec3& from, const Vec3& to)
{
    return std::atan2(to.y - from.y, to.x - from.x) * 180.0 / kPi;
}

double DegreesBetween(double a, double b)
{
    return std::abs(std::remainder(a - b, 360.0));
}

MeleeContact CheckMeleeContact(const CombatState& state, const Creature& attacker, const Creature& target)
{
    const Vec3 start = attacker.feet + Vec3{0.0, 0.0, 1.2};
    const Vec3 offset = target.feet + Vec3{0.0, 0.0, 1.2} - start;
    const std::optional<SweepHit> hit =
        SweepSphere(state.world, start, NormalizeOr(offset, {1.0, 0.0, 0.0}), Length(offset), 0.0, attacker.id);
    if (!hit || (hit->kind == HitKind::Creature && hit->id == target.id))
    {
        return MeleeContact::Body;
    }
    return hit->kind == HitKind::Obstacle && hit->id == kFirstCarriedShieldId + target.id ? MeleeContact::CarriedShield
                                                                                          : MeleeContact::Blocked;
}

bool IsTargetAllowed(const CombatState& state, const Unit& unit, const ActionSpec& action, int targetId)
{
    const Unit* wanted = FindUnit(state, targetId);
    if (wanted != nullptr && !IsTargetable(*wanted, unit.team))
    {
        return false;
    }
    if (action.ignoresChallenge)
    {
        return true;
    }
    const Unit* challenger = FindUnit(state, unit.challengedBy);
    if (challenger == nullptr || !challenger->standing || challenger->id == targetId)
    {
        return true;
    }
    const double gap = GapBetween(unit.body, challenger->body);
    for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
    {
        const ActionSpec& option = unit.spec.actions[i];
        if (!CanUseAction(state, unit, i) || gap > option.range)
        {
            continue;
        }
        if ((option.kind == ActionKind::Melee && CheckMeleeContact(state, unit.body, challenger->body) != MeleeContact::Blocked) ||
            ((option.kind == ActionKind::Projectile || option.kind == ActionKind::Mind) && FindAimPoint(state.world, unit.id, challenger->id)))
        {
            return false;
        }
    }
    return true;
}

double GapBetween(const Creature& a, const Creature& b)
{
    return std::hypot(a.feet.x - b.feet.x, a.feet.y - b.feet.y) - a.radius - b.radius;
}

Unit* FindUnit(CombatState& state, int unitId)
{
    for (Unit& unit : state.units)
    {
        if (unit.id == unitId)
        {
            return &unit;
        }
    }
    return nullptr;
}

const Unit* FindUnit(const CombatState& state, int unitId)
{
    for (const Unit& unit : state.units)
    {
        if (unit.id == unitId)
        {
            return &unit;
        }
    }
    return nullptr;
}

CombatState StartCombat(const Arena& arena, const std::vector<UnitSpec>& party, const std::vector<UnitSpec>& enemies,
    const AimTuning& aim, std::uint64_t seed)
{
    CombatState state;
    state.bounds = arena.bounds;
    state.world.obstacles = arena.obstacles;
    state.aim = aim;
    state.random = RandomStream(seed, StreamId::Combat);

    const auto place = [&state](const std::vector<UnitSpec>& specs, const std::vector<Vec3>& spots, int team)
    {
        for (std::size_t i = 0; i < specs.size() && i < spots.size(); ++i)
        {
            Unit unit;
            unit.id = static_cast<int>(state.units.size()) + 1;
            unit.team = team;
            unit.spec = specs[i];
            unit.health = specs[i].health;
            unit.carriedShieldHealth = specs[i].carriedShieldHealth;
            unit.usesSpent.assign(specs[i].actions.size(), 0);
            unit.readyOnTurn.assign(specs[i].actions.size(), 0);
            unit.body = {unit.id, team, spots[i]};
            state.world.creatures.push_back(unit.body);
            state.units.push_back(unit);
            Face(state, state.units.back(), team == kPartyTeam ? 0.0 : 180.0);
        }
    };
    place(party, arena.partySpots, kPartyTeam);
    place(enemies, arena.enemySpots, kEnemyTeam);

    for (const Unit& unit : state.units)
    {
        state.turnOrder.push_back(unit.id);
    }
    std::stable_sort(state.turnOrder.begin(), state.turnOrder.end(), [&state](int a, int b)
        { return FindUnit(state, a)->spec.initiative > FindUnit(state, b)->spec.initiative; });

    // Constructs get their place now, so nothing is added to the unit list in the middle of a turn.
    const std::size_t summoners = state.units.size();
    for (std::size_t u = 0; u < summoners; ++u)
    {
        for (std::size_t a = 0; a < state.units[u].spec.actions.size(); ++a)
        {
            const std::shared_ptr<const UnitSpec> spec = state.units[u].spec.actions[a].summonSpec;
            if (spec == nullptr)
            {
                continue;
            }
            Unit construct;
            construct.id = static_cast<int>(state.units.size()) + 1;
            construct.team = state.units[u].team;
            construct.spec = *spec;
            construct.body = {construct.id, construct.team, state.units[u].body.feet};
            construct.standing = false;
            construct.usesSpent.assign(spec->actions.size(), 0);
            construct.readyOnTurn.assign(spec->actions.size(), 0);
            construct.summonerId = state.units[u].id;
            const auto turn = std::find(state.turnOrder.begin(), state.turnOrder.end(), construct.summonerId);
            state.turnOrder.insert(turn + 1, construct.id);
            state.units.push_back(construct);
        }
    }
    return state;
}

int WinningTeam(const CombatState& state)
{
    bool partyStands = false;
    bool enemiesStand = false;
    for (const Unit& unit : state.units)
    {
        const bool counts = unit.standing && !unit.spec.isConstruct;
        partyStands = partyStands || (counts && unit.team == kPartyTeam);
        enemiesStand = enemiesStand || (counts && unit.team == kEnemyTeam);
    }
    if (partyStands && enemiesStand)
    {
        return kNoTeam;
    }
    return partyStands ? kPartyTeam : kEnemyTeam;
}

int StartNextTurn(CombatState& state, CombatEvents& events)
{
    while (WinningTeam(state) == kNoTeam)
    {
        ++state.turnIndex;
        if (state.turnIndex >= static_cast<int>(state.turnOrder.size()) || state.round == 0)
        {
            state.turnIndex = 0;
            ++state.round;
            events.push_back({CombatEventType::RoundStarted, kNoCreature, kNoCreature, {}, {}, static_cast<double>(state.round)});
            for (Unit& unit : state.units)
            {
                unit.reactionReady = true;
            }
        }
        Unit& unit = *FindUnit(state, state.turnOrder[static_cast<std::size_t>(state.turnIndex)]);
        // Effects that last until the owner's next turn end on time even if the owner has fallen.
        EndEffectsOwnedBy(state, unit.id, events);
        if (!unit.standing)
        {
            continue;
        }
        unit.actionPoints = unit.spec.actionPoints;
        unit.movementLeft = unit.spec.moveMeters * unit.moveScale;
        unit.actionsUsed.clear();
        unit.hasAttacked = false;
        unit.streak = 0;
        unit.streakTarget = kNoCreature;
        ++unit.turnsTaken;
        events.push_back({CombatEventType::TurnStarted, unit.id, unit.id, unit.body.feet, unit.body.feet, 0.0});
        for (const HazardArea& hazard : state.hazards)
        {
            if (IsInside(hazard, unit.body.feet))
            {
                LoseHealth(state, unit, hazard.ownerId, hazard.damage, 0.0, events);
            }
        }
        const std::vector<LingeringDamage> lingering = unit.lingering; // the unit may fall partway through
        for (const LingeringDamage& effect : lingering)
        {
            LoseHealth(state, unit, effect.sourceId, effect.damage, 0.0, events);
        }
        for (LingeringDamage& effect : unit.lingering)
        {
            --effect.turnsLeft;
        }
        std::erase_if(unit.lingering, [](const LingeringDamage& effect) { return effect.turnsLeft <= 0; });
        if (unit.standing)
        {
            return unit.id;
        }
    }
    return kNoCreature;
}

bool CanUseAction(const CombatState&, const Unit& unit, std::size_t actionIndex)
{
    if (!unit.standing || actionIndex >= unit.spec.actions.size())
    {
        return false;
    }
    const ActionSpec& action = unit.spec.actions[actionIndex];
    const bool used = std::find(unit.actionsUsed.begin(), unit.actionsUsed.end(), static_cast<int>(actionIndex)) !=
        unit.actionsUsed.end();
    const bool spent = action.usesPerFight > 0 && unit.usesSpent[actionIndex] >= action.usesPerFight;
    const bool recharging = unit.turnsTaken < unit.readyOnTurn[actionIndex];
    return unit.actionPoints >= action.cost && !(action.oncePerTurn && used) && !spent && !recharging &&
        (!action.followsAttack || unit.hasAttacked);
}

bool MoveUnit(CombatState& state, int unitId, const Vec3& destination, CombatEvents& events, std::optional<double> endFacing)
{
    Unit* unit = FindUnit(state, unitId);
    if (unit == nullptr || !unit->standing)
    {
        return false;
    }
    const WalkMap map(state.world, state.bounds, unitId, unit->movementLeft);
    WalkPath path = map.PathTo(destination);
    if (path.points.size() < 2)
    {
        return false;
    }
    const Vec3 from = unit->body.feet;
    unit->movementLeft = std::max(0.0, unit->movementLeft - path.length);
    unit->facingDegrees = endFacing.value_or(FacingToward(path.points[path.points.size() - 2], path.points.back()));
    double walked = 0.0;
    for (const Departure& departure : FindDepartures(state, *unit, path.points))
    {
        Unit& watcher = *FindUnit(state, departure.watcherId);
        const ActionSpec* swing = OpportunityAttack(watcher);
        if (swing == nullptr)
        {
            continue; // it has already reacted this round
        }
        // Stop where the enemy still reaches, take the hit there, then walk on.
        WalkAlong(state, *unit, RestOfPath(CutPath(path.points, departure.distance), walked), events);
        walked = departure.distance;
        watcher.reactionReady = false;
        ActionSpec single = *swing;
        single.arcDegrees = 0.0;
        single.push = 0.0;
        events.push_back({CombatEventType::Reacted, watcher.id, unitId, watcher.body.feet, unit->body.feet, 0.0});
        Face(state, watcher, FacingToward(watcher.body.feet, unit->body.feet));
        SwingAt(state, watcher, single, unitId, events);
        EndAttack(watcher, events);
        if (!unit->standing)
        {
            path.points = CutPath(path.points, walked); // it got no further than this
            break;
        }
    }
    if (unit->standing)
    {
        WalkAlong(state, *unit, RestOfPath(path.points, walked), events);
    }
    events.push_back({CombatEventType::Turned, unitId, unitId, unit->body.feet, unit->body.feet, unit->facingDegrees});

    for (Unit& other : state.units)
    {
        if (other.standing && other.team != unit->team && GapBetween(other.body, unit->body) < kNoticeDistance)
        {
            Reveal(other, events);
        }
    }
    for (const HazardArea& hazard : state.hazards)
    {
        if (!IsInside(hazard, from) && CrossesHazard(hazard, path.points))
        {
            LoseHealth(state, *unit, hazard.ownerId, hazard.damage, 0.0, events);
        }
    }
    return true;
}

bool TurnUnit(CombatState& state, int unitId, double facingDegrees, CombatEvents& events)
{
    Unit* unit = FindUnit(state, unitId);
    if (unit == nullptr || !unit->standing)
    {
        return false;
    }
    const double cost = DegreesBetween(unit->facingDegrees, facingDegrees) * kTurnCostPerDegree;
    if (cost > unit->movementLeft + 1e-9)
    {
        return false;
    }
    unit->movementLeft = std::max(0.0, unit->movementLeft - cost);
    Face(state, *unit, facingDegrees);
    events.push_back({CombatEventType::Turned, unitId, unitId, unit->body.feet, unit->body.feet, facingDegrees});
    return true;
}

ShotSpec ShotFor(const CombatState& state, const Unit& shooter, const ActionSpec& action, int targetId)
{
    ShotSpec shot;
    shot.range = action.range;
    shot.damage = HitDamage(shooter, action);
    shot.coneHalfAngleDegrees = ConeHalfAngleFor(state.aim, shooter.spec.perception) * action.coneScale * shooter.aimPenalty;
    const Unit* target = FindUnit(state, targetId);
    const Unit* marker = target != nullptr ? FindUnit(state, target->markedBy) : nullptr;
    if (marker != nullptr && marker->team == shooter.team)
    {
        shot.coneHalfAngleDegrees *= kMarkedConeScale;
    }
    return shot;
}

bool UseAction(CombatState& state, int unitId, std::size_t actionIndex, const ActionTarget& target, CombatEvents& events)
{
    Unit* unit = FindUnit(state, unitId);
    if (unit == nullptr || !CanUseAction(state, *unit, actionIndex))
    {
        return false;
    }
    const ActionSpec& action = unit->spec.actions[actionIndex];
    Unit* targetUnit = FindUnit(state, target.unitId);
    if (IsAttack(action.kind) && !IsTargetAllowed(state, *unit, action, target.unitId))
    {
        return false;
    }
    // Attacking turns the unit toward its target for free. Turning back costs movement.
    const auto faceTarget = [&](const Vec3& point)
    {
        Face(state, *unit, FacingToward(unit->body.feet, point));
        events.push_back({CombatEventType::Turned, unitId, unitId, unit->body.feet, unit->body.feet, unit->facingDegrees});
    };
    const auto pay = [&]
    {
        unit->actionPoints -= action.cost;
        if (action.oncePerTurn)
        {
            unit->actionsUsed.push_back(static_cast<int>(actionIndex));
        }
        unit->hasAttacked = unit->hasAttacked || IsAttack(action.kind);
        ++unit->usesSpent[actionIndex];
        unit->readyOnTurn[actionIndex] = action.cooldown > 0 ? unit->turnsTaken + action.cooldown : 0;
    };

    switch (action.kind)
    {
    case ActionKind::Projectile:
    {
        pay();
        faceTarget(target.point);
        const ShotSpec shot = ShotFor(state, *unit, action, target.unitId);
        for (int i = 0; i < action.count; ++i)
        {
            for (const CombatEvent& result : ResolveShot(state.world, unitId, target.point, shot, state.random))
            {
                events.push_back(result);
                Unit* struck = result.type == CombatEventType::CreatureHit ? FindUnit(state, result.targetId) : nullptr;
                if (struck != nullptr)
                {
                    Strike(state, *struck, unitId, action, shot.damage, events);
                }
                else if (result.type == CombatEventType::ObstacleHit)
                {
                    HitCarriedShield(state, result.targetId, unitId, shot.damage, events);
                }
            }
        }
        EndAttack(*unit, events);
        return true;
    }
    case ActionKind::Melee:
    {
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit == unit ||
            GapBetween(unit->body, targetUnit->body) > action.range)
        {
            return false;
        }
        if (CheckMeleeContact(state, unit->body, targetUnit->body) == MeleeContact::Blocked)
        {
            return false;
        }
        pay();
        faceTarget(targetUnit->body.feet);
        SwingAt(state, *unit, action, targetUnit->id, events);
        EndAttack(*unit, events);
        return true;
    }
    case ActionKind::Mind:
    case ActionKind::Shove:
    {
        if (targetUnit == nullptr || targetUnit->team == unit->team || GapBetween(unit->body, targetUnit->body) > action.range ||
            !FindAimPoint(state.world, unitId, targetUnit->id))
        {
            return false;
        }
        pay();
        faceTarget(targetUnit->body.feet);
        const double damage = HitDamage(*unit, action);
        const Vec3 offset = targetUnit->body.feet - unit->body.feet;
        events.push_back({CombatEventType::CreatureHit, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, damage});
        Strike(state, *targetUnit, unitId, action, damage, events);
        Push(state, *targetUnit, unitId, NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0}), action.push, events);
        EndAttack(*unit, events);
        return true;
    }
    case ActionKind::Blast:
    {
        const Vec3 aimed{target.point.x, target.point.y, unit->body.feet.z};
        if (Length(aimed - unit->body.feet) > action.range)
        {
            return false;
        }
        pay();
        faceTarget(aimed);
        Explode(state, unitId, action, ScatterLanding(state, *unit, action, aimed), HitDamage(*unit, action), events);
        EndAttack(*unit, events);
        return true;
    }
    case ActionKind::Shield:
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit->team != unit->team ||
            GapBetween(unit->body, targetUnit->body) > action.range)
        {
            return false;
        }
        pay();
        targetUnit->shield = std::max(targetUnit->shield, action.amount); // shields refresh, they don't stack
        events.push_back({CombatEventType::Shielded, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, action.amount});
        return true;
    case ActionKind::Mark:
        if (targetUnit == nullptr || !IsTargetable(*targetUnit, unit->team) || targetUnit->team == unit->team ||
            GapBetween(unit->body, targetUnit->body) > action.range || !FindAimPoint(state.world, unitId, targetUnit->id))
        {
            return false;
        }
        pay();
        targetUnit->markedBy = unitId;
        events.push_back({CombatEventType::Marked, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, 0.0});
        return true;
    case ActionKind::RaiseWall:
    {
        const Vec3 offset = target.point - unit->body.feet;
        const Vec3 direction = NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0});
        const Vec3 base = unit->body.feet + direction * (unit->body.radius + 0.25);
        Obstacle wall;
        wall.id = state.nextObstacleId;
        wall.center = base + Vec3{0.0, 0.0, 0.8};
        wall.halfSize = {0.08, action.radius, 0.8};
        wall.yawDegrees = std::atan2(direction.y, direction.x) * 180.0 / kPi;
        wall.letsThroughTeam = unit->team;
        CollisionWorld only;
        only.obstacles.push_back(wall);
        for (const Creature& creature : state.world.creatures)
        {
            // Not through someone standing there.
            if (creature.id != unitId &&
                SweepSphere(only, creature.feet + Vec3{0.0, 0.0, 0.8}, {0.0, 0.0, 1.0}, 0.0, creature.radius))
            {
                return false;
            }
        }
        pay();
        ++state.nextObstacleId;
        state.world.obstacles.push_back(wall);
        state.walls.push_back({unitId, wall.id});
        events.push_back({CombatEventType::WallRaised, unitId, wall.id, unit->body.feet, wall.center, 0.0});
        return true;
    }
    case ActionKind::Hazard:
        if (Length(target.point - unit->body.feet) > action.range + action.radius)
        {
            return false;
        }
        pay();
        state.hazards.push_back({unitId, {target.point.x, target.point.y, unit->body.feet.z}, action.radius, action.damage, action.rounds});
        events.push_back({CombatEventType::HazardPlaced, unitId, kNoCreature, unit->body.feet, state.hazards.back().center, action.radius});
        return true;
    case ActionKind::HelpUp:
        if (targetUnit == nullptr || targetUnit->standing || !targetUnit->spec.canBeHelpedUp ||
            targetUnit->team != unit->team || GapBetween(unit->body, targetUnit->body) > action.range ||
            !IsHelpSpotFree(state, *targetUnit))
        {
            return false;
        }
        pay();
        targetUnit->standing = true;
        targetUnit->health = targetUnit->spec.health * action.amount;
        state.world.creatures.push_back(targetUnit->body);
        PlaceCarriedShield(state, *targetUnit);
        events.push_back({CombatEventType::HelpedUp, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, targetUnit->health});
        return true;
    case ActionKind::Challenge:
        pay();
        for (Unit& other : state.units)
        {
            if (other.standing && other.team != unit->team && GapBetween(unit->body, other.body) <= action.radius)
            {
                other.challengedBy = unitId;
                events.push_back({CombatEventType::Challenged, unitId, other.id, unit->body.feet, other.body.feet, 0.0});
            }
        }
        return true;
    case ActionKind::Heal:
    {
        const auto canHeal = [&](const Unit& ally)
        {
            const double reach = action.radius > 0.0 ? action.radius : action.range;
            return ally.standing && ally.team == unit->team && !ally.spec.isConstruct && ally.health < ally.spec.health &&
                (action.radius > 0.0 || ally.id == target.unitId) && (ally.id == unitId || GapBetween(unit->body, ally.body) <= reach);
        };
        if (std::none_of(state.units.begin(), state.units.end(), canHeal))
        {
            return false;
        }
        pay();
        for (Unit& ally : state.units)
        {
            if (canHeal(ally))
            {
                Restore(ally, unitId, action.amount, events);
            }
        }
        return true;
    }
    case ActionKind::Empower:
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit->team != unit->team ||
            (targetUnit != unit && GapBetween(unit->body, targetUnit->body) > action.range))
        {
            return false;
        }
        pay();
        targetUnit->bonusDamage = std::max(targetUnit->bonusDamage, action.amount); // refreshes, doesn't stack
        events.push_back({CombatEventType::Empowered, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, action.amount});
        return true;
    case ActionKind::Rush:
        pay();
        unit->movementLeft += action.amount;
        unit->bonusDamage = std::max(unit->bonusDamage, action.damage);
        events.push_back({CombatEventType::Rushed, unitId, unitId, unit->body.feet, unit->body.feet, action.amount});
        return true;
    case ActionKind::Hide:
        for (const Unit& other : state.units)
        {
            if (!other.standing || other.team == unit->team)
            {
                continue;
            }
            const std::optional<AimSolution> view =
                action.needsCover ? FindAimPoint(state.world, other.id, unitId) : std::optional<AimSolution>{};
            if (GapBetween(unit->body, other.body) < action.range || (view && view->exposure > kMostExposureInCover))
            {
                return false;
            }
        }
        pay();
        unit->movementLeft = 0.0;
        unit->hidden = true;
        unit->ambushScale = action.amount;
        events.push_back({CombatEventType::Hidden, unitId, unitId, unit->body.feet, unit->body.feet, 0.0});
        return true;
    case ActionKind::Suppress:
        if (Length(target.point - unit->body.feet) > action.range)
        {
            return false;
        }
        pay();
        faceTarget(target.point);
        for (Unit& other : state.units)
        {
            const double away = std::hypot(other.body.feet.x - target.point.x, other.body.feet.y - target.point.y);
            if (other.standing && other.team != unit->team && away <= action.radius)
            {
                Hinder(other, unitId, action.aimPenalty, action.moveScale, events);
                if (action.drawsFire)
                {
                    other.challengedBy = unitId;
                    events.push_back({CombatEventType::Challenged, unitId, other.id, unit->body.feet, other.body.feet, 0.0});
                }
            }
        }
        return true;
    case ActionKind::Sanctuary:
        pay();
        state.sanctuaries.push_back({unitId, unit->team, unit->body.feet, action.radius, action.amount});
        events.push_back({CombatEventType::SanctuaryPlaced, unitId, kNoCreature, unit->body.feet, unit->body.feet, action.radius});
        return true;
    case ActionKind::Catalyze:
    {
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit->team == unit->team || targetUnit->lingering.empty() ||
            GapBetween(unit->body, targetUnit->body) > action.range)
        {
            return false;
        }
        pay();
        double total = 0.0;
        for (const LingeringDamage& effect : targetUnit->lingering)
        {
            total += effect.damage;
        }
        LoseHealth(state, *targetUnit, unitId, total, 0.0, events);
        return true;
    }
    case ActionKind::Summon:
    {
        const auto construct = std::find_if(state.units.begin(), state.units.end(),
            [&](const Unit& other) { return other.summonerId == unitId && other.spec.id == action.summons; });
        if (construct == state.units.end())
        {
            return false;
        }
        Creature body = construct->body;
        body.feet = {target.point.x, target.point.y, unit->body.feet.z};
        if (Length(body.feet - unit->body.feet) > action.range || !IsStandingRoom(state, body))
        {
            return false;
        }
        pay();
        std::erase_if(state.world.creatures, [&body](const Creature& creature) { return creature.id == body.id; });
        construct->body = body;
        construct->standing = true;
        construct->health = construct->spec.health;
        construct->facingDegrees = unit->facingDegrees;
        state.world.creatures.push_back(body);
        events.push_back({CombatEventType::Summoned, unitId, construct->id, unit->body.feet, body.feet, 0.0});
        return true;
    }
    }
    return false;
}
}
