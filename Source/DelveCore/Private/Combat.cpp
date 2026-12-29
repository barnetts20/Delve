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

void TakeDown(CombatState& state, Unit& unit, int sourceId, CombatEvents& events)
{
    unit.health = 0.0;
    unit.shield = 0.0;
    unit.standing = false;
    unit.markedBy = kNoCreature;
    unit.challengedBy = kNoCreature;
    PlaceCarriedShield(state, unit);
    std::erase_if(state.world.creatures, [&unit](const Creature& creature) { return creature.id == unit.id; });
    events.push_back({unit.spec.canBeHelpedUp ? CombatEventType::Downed : CombatEventType::Died, sourceId, unit.id,
        unit.body.feet, unit.body.feet, 0.0});
}

// Armor only counts against hits, not against fire or falling into something.
void LoseHealth(CombatState& state, Unit& target, int sourceId, double damage, double armor, CombatEvents& events)
{
    if (!target.standing || damage <= 0.0)
    {
        return;
    }
    const double absorbed = std::min(target.shield, damage);
    target.shield -= absorbed;
    const double past = damage - absorbed;
    const double lost = std::min(target.health, std::max(past - armor, past * kArmorAlwaysLetsThrough));
    target.health -= lost;
    events.push_back({CombatEventType::Damaged, sourceId, target.id, target.body.feet, target.body.feet, lost});
    if (target.health <= 1e-9)
    {
        TakeDown(state, target, sourceId, events);
    }
}

bool CanReactTo(const Unit& reactor, const Unit& target, bool isProjectile)
{
    if (!reactor.standing || !reactor.reactionReady || reactor.team != target.team)
    {
        return false;
    }
    switch (reactor.spec.reaction.kind)
    {
    case ReactionKind::None: return false;
    case ReactionKind::Self: return reactor.id == target.id;
    case ReactionKind::SelfProjectile: return reactor.id == target.id && isProjectile;
    case ReactionKind::SelfOrAlly:
        return reactor.id == target.id || GapBetween(reactor.body, target.body) <= reactor.spec.reaction.range;
    }
    return false;
}

// Reactions are automatic for now: the target's own first, then a nearby ally's.
void TakeHit(CombatState& state, Unit& target, int sourceId, double damage, bool isProjectile, CombatEvents& events)
{
    Unit* reactor = CanReactTo(target, target, isProjectile) ? &target : nullptr;
    for (Unit& unit : state.units)
    {
        if (reactor == nullptr && CanReactTo(unit, target, isProjectile))
        {
            reactor = &unit;
        }
    }
    if (reactor != nullptr && damage > 0.0)
    {
        const double reduced = std::min(damage, reactor->spec.reaction.reduction);
        reactor->reactionReady = false;
        damage -= reduced;
        events.push_back({CombatEventType::Reacted, reactor->id, target.id, reactor->body.feet, target.body.feet, reduced});
    }
    LoseHealth(state, target, sourceId, damage, target.spec.armor, events);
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
    }
}

bool IsHelpSpotFree(const CombatState& state, const Unit& downed)
{
    return std::none_of(state.world.creatures.begin(), state.world.creatures.end(),
        [&downed](const Creature& other) { return GapBetween(other, downed.body) < 0.0; });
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
            (option.kind == ActionKind::Projectile && FindAimPoint(state.world, unit.id, challenger->id)))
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
    return state;
}

int WinningTeam(const CombatState& state)
{
    bool partyStands = false;
    bool enemiesStand = false;
    for (const Unit& unit : state.units)
    {
        partyStands = partyStands || (unit.standing && unit.team == kPartyTeam);
        enemiesStand = enemiesStand || (unit.standing && unit.team == kEnemyTeam);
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
        unit.movementLeft = unit.spec.moveMeters;
        unit.actionsUsed.clear();
        events.push_back({CombatEventType::TurnStarted, unit.id, unit.id, unit.body.feet, unit.body.feet, 0.0});
        for (const HazardArea& hazard : state.hazards)
        {
            if (IsInside(hazard, unit.body.feet))
            {
                LoseHealth(state, unit, hazard.ownerId, hazard.damage, 0.0, events);
            }
        }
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
    return unit.actionPoints >= action.cost && !(action.oncePerTurn && used);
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
    SetFeet(state, *unit, path.points.back());
    events.push_back({CombatEventType::Moved, unitId, unitId, from, unit->body.feet, path.length, path.points});
    events.push_back({CombatEventType::Turned, unitId, unitId, unit->body.feet, unit->body.feet, unit->facingDegrees});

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
    shot.damage = action.damage;
    shot.coneHalfAngleDegrees = ConeHalfAngleFor(state.aim, shooter.spec.perception) * action.coneScale;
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
    const bool isAttack = action.kind == ActionKind::Projectile || action.kind == ActionKind::Melee;
    if (isAttack && !IsTargetAllowed(state, *unit, action, target.unitId))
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
                    TakeHit(state, *struck, unitId, shot.damage, true, events);
                }
                else if (result.type == CombatEventType::ObstacleHit)
                {
                    HitCarriedShield(state, result.targetId, unitId, shot.damage, events);
                }
            }
        }
        return true;
    }
    case ActionKind::Melee:
    {
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit == unit ||
            GapBetween(unit->body, targetUnit->body) > action.range)
        {
            return false;
        }
        const MeleeContact contact = CheckMeleeContact(state, unit->body, targetUnit->body);
        if (contact == MeleeContact::Blocked)
        {
            return false;
        }
        pay();
        faceTarget(targetUnit->body.feet);
        if (contact == MeleeContact::CarriedShield)
        {
            HitCarriedShield(state, kFirstCarriedShieldId + targetUnit->id, unitId, action.damage * kBashingVsCarriedShield, events);
            return true;
        }
        const Vec3 offset = targetUnit->body.feet - unit->body.feet;
        const Vec3 direction = NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0});
        events.push_back({CombatEventType::CreatureHit, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, action.damage});
        TakeHit(state, *targetUnit, unitId, action.damage, false, events);
        Push(state, *targetUnit, unitId, direction, action.push, events);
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
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit->team == unit->team ||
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
    }
    return false;
}
}
