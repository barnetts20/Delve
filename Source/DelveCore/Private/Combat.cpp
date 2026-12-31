#include "DelveCore/Combat.h"

#include "DelveCore/Cards.h"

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
constexpr double kMostWeakened = 0.45;
constexpr double kBleedShare = 0.2;
constexpr double kBurnShare = 0.3;
constexpr double kChillPerHit = 0.15;
constexpr int kHitsToFreeze = 4;
constexpr double kJumpShare = 0.25;
constexpr double kJumpDistance = 2.5;
constexpr double kArmorEatenPerHit = 0.5;
constexpr double kHolyShieldShare = 0.2;
constexpr double kMostHolyShield = 0.1; // of the ally's health
constexpr double kOverchannelCost = 0.02;
constexpr double kHealthAfterFight = 0.1;     // for anyone still down when the fight is won

double LoseHealth(CombatState& state, Unit& target, int sourceId, double damage, double armor, CombatEvents& events,
    double absorbedShare = 1.0, DamageType type = DamageType::Plain);
bool FreeAttack(CombatState& state, Unit& unit, Unit& target, CombatEvents& events);
double ArmorAgainst(const Unit& target, const ActionSpec& action);
double Restore(Unit& target, int sourceId, double amount, CombatEvents& events);

bool Has(const Unit& unit, PassiveKind kind)
{
    return PassiveValue(unit, kind) > 0.0;
}

void SpendReaction(Unit& unit)
{
    if (unit.extraReactions > 0)
    {
        --unit.extraReactions;
    }
    else
    {
        unit.reactionReady = false;
    }
}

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
        const double returns = owner->shieldReturned ? 0.0 : PassiveValue(*owner, PassiveKind::ShieldReturns);
        owner->shieldReturned = owner->shieldReturned || returns > 0.0;
        owner->carriedShieldHealth = owner->spec.carriedShieldHealth * returns;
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

Unit* NearestStanding(CombatState& state, const Vec3& point, int team, double within, int exceptId)
{
    Unit* nearest = nullptr;
    double best = within;
    for (Unit& unit : state.units)
    {
        const double away = std::hypot(unit.body.feet.x - point.x, unit.body.feet.y - point.y);
        if (unit.standing && unit.team == team && unit.id != exceptId && away <= best)
        {
            best = away;
            nearest = &unit;
        }
    }
    return nearest;
}

// Everything that happens because someone fell.
void AfterKill(CombatState& state, int killerId, const Unit& victim, const std::vector<LingeringDamage>& lingering, CombatEvents& events)
{
    const Vec3 where = victim.body.feet;
    const int victimTeam = victim.team;
    const double victimHealth = victim.spec.health;
    if (victim.spec.isConstruct)
    {
        const Unit* maker = FindUnit(state, victim.summonerId);
        const double blast = maker != nullptr ? victimHealth * PassiveValue(*maker, PassiveKind::DeathBlast) : 0.0;
        for (Unit& near : state.units)
        {
            if (blast > 0.0 && near.team != victimTeam && std::hypot(near.body.feet.x - where.x, near.body.feet.y - where.y) <= 3.0)
            {
                LoseHealth(state, near, maker->id, blast, 0.0, events);
            }
        }
        return;
    }
    const bool spreads = std::any_of(lingering.begin(), lingering.end(), [&state](const LingeringDamage& effect)
    {
        const Unit* source = FindUnit(state, effect.sourceId);
        return source != nullptr && Has(*source, PassiveKind::LingerSpread);
    });
    for (Unit& near : state.units)
    {
        const bool reached = near.standing && near.team == victimTeam && std::hypot(near.body.feet.x - where.x, near.body.feet.y - where.y) <= 4.0;
        if (spreads && reached)
        {
            near.lingering.insert(near.lingering.end(), lingering.begin(), lingering.end());
            events.push_back({CombatEventType::Lingering, killerId, near.id, where, near.body.feet, lingering.front().damage});
        }
    }
    Unit* killer = FindUnit(state, killerId);
    if (killer == nullptr || killer->team == victimTeam)
    {
        return;
    }
    killer->killedNow = true;
    const std::vector<Injury> hurtBy = victim.hurtBy;
    const bool isActive = state.turnIndex >= 0 && state.turnIndex < static_cast<int>(state.turnOrder.size());
    const int activeId = isActive ? state.turnOrder[static_cast<std::size_t>(state.turnIndex)] : kNoCreature;
    for (Unit& helper : state.units)
    {
        const bool helped = helper.id == killerId || std::any_of(hurtBy.begin(), hurtBy.end(),
            [&](const Injury& injury) { return injury.sourceId == helper.id && injury.round == state.round; });
        if (!helped || helper.team == victimTeam || !helper.standing)
        {
            continue;
        }
        ++helper.kills;
        if (Has(helper, PassiveKind::KillPoint) && !helper.pointReturned)
        {
            helper.pointReturned = true;
            const int points = static_cast<int>(PassiveValue(helper, PassiveKind::KillPoint));
            (helper.id == activeId ? helper.actionPoints : helper.pointsOwed) += points;
        }
        if (Has(helper, PassiveKind::KillEmpower))
        {
            const auto weapon = std::find_if(helper.spec.actions.begin(), helper.spec.actions.end(),
                [](const ActionSpec& action) { return action.tag == kMainHand; });
            const double attack = weapon != helper.spec.actions.end() ? weapon->damage * weapon->count : 0.0;
            // The attack that killed is still going on, so this has to wait until it is over.
            helper.bonusOwed = std::max(helper.bonusOwed, attack * PassiveValue(helper, PassiveKind::KillEmpower));
        }
        Restore(helper, helper.id, helper.spec.health * PassiveValue(helper, PassiveKind::KillHeal), events);
    }
    const double chain = victimHealth * PassiveValue(*killer, PassiveKind::KillChain);
    if (Unit* next = chain > 0.0 ? NearestStanding(state, where, victimTeam, 5.0, victim.id) : nullptr)
    {
        LoseHealth(state, *next, killerId, chain, 0.0, events);
    }
}

// Armor only counts against hits, not against fire or falling into something.
// Returns the health lost.
double LoseHealth(CombatState& state, Unit& target, int sourceId, double damage, double armor, CombatEvents& events,
    double absorbedShare, DamageType type)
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
    const double stopped = target.spec.resist[static_cast<std::size_t>(type)];
    const double lost = std::min(target.health, std::max(past - armor, past * kArmorAlwaysLetsThrough) * std::max(0.0, 1.0 - stopped));
    target.health -= lost;
    target.maintainedTurns = lost > 0.0 ? 0 : target.maintainedTurns;
    if (type == DamageType::Caustic && lost > 0.0)
    {
        target.armorLost = std::min(target.spec.armor, target.armorLost + kArmorEatenPerHit);
    }
    const Unit* source = FindUnit(state, sourceId);
    if (source != nullptr && source->team != target.team && lost > 0.0)
    {
        const int credited = source->summonerId != kNoCreature ? source->summonerId : sourceId;
        std::erase_if(target.hurtBy, [credited](const Injury& injury) { return injury.sourceId == credited; });
        target.hurtBy.push_back({credited, state.round});
    }
    events.push_back({CombatEventType::Damaged, sourceId, target.id, target.body.feet, target.body.feet, lost});
    if (target.health <= 1e-9 && Has(target, PassiveKind::SurviveOnce) && !target.survived)
    {
        target.survived = true;
        target.health = std::max(1.0, target.spec.health * PassiveValue(target, PassiveKind::SurviveOnce));
    }
    if (target.health <= 1e-9)
    {
        const std::vector<LingeringDamage> lingering = target.lingering;
        TakeDown(state, target, sourceId, events);
        AfterKill(state, sourceId, target, lingering, events);
    }
    else if (target.health < target.spec.health * 0.3 && Has(target, PassiveKind::SecondWind) && !target.caughtBreath)
    {
        target.caughtBreath = true;
        Restore(target, target.id, target.spec.health * PassiveValue(target, PassiveKind::SecondWind), events);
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
        SpendReaction(*reactor);
        damage -= reduced;
        events.push_back({CombatEventType::Reacted, reactor->id, target.id, reactor->body.feet, target.body.feet, reduced});
        Unit* attacker = FindUnit(state, sourceId);
        if (attacker != nullptr && attacker->team != target.team && reactor->id == target.id && Has(target, PassiveKind::Reflect))
        {
            LoseHealth(state, *attacker, target.id, reduced * PassiveValue(target, PassiveKind::Reflect), 0.0, events);
        }
    }
    const bool isMind = action.kind == ActionKind::Mind;
    const double shieldShare = action.absorbedShare * (action.damageType == DamageType::Electric ? 0.5 : 1.0);
    return LoseHealth(state, target, sourceId, damage, ArmorAgainst(target, action), events, isMind ? 0.0 : shieldShare, action.damageType);
}

void Hinder(Unit& target, int sourceId, double aimPenalty, double moveScale, CombatEvents& events)
{
    target.hinderedBy = sourceId;
    target.aimPenalty = std::max(target.aimPenalty, aimPenalty);
    target.moveScale = std::min(target.moveScale, moveScale);
    events.push_back({CombatEventType::Hindered, sourceId, target.id, target.body.feet, target.body.feet, aimPenalty});
}

double ArmorAgainst(const Unit& target, const ActionSpec& action)
{
    const DamageType type = action.damageType;
    if (action.ignoresArmor || action.kind == ActionKind::Mind || type == DamageType::Electric || type == DamageType::Psychic)
    {
        return 0.0;
    }
    const double counts = type == DamageType::Pierce || !IsPhysical(type) ? 0.5 : 1.0;
    return std::max(0.0, target.spec.armor - target.armorLost) * action.absorbedShare * counts;
}

void AddLingering(Unit& target, int sourceId, double total, int turns, DamageType type, CombatEvents& events)
{
    if (!target.spec.isLiving && (type == DamageType::Poison || IsPhysical(type)))
    {
        return;
    }
    target.lingering.push_back({sourceId, total / turns, turns, type});
    events.push_back({CombatEventType::Lingering, sourceId, target.id, target.body.feet, target.body.feet, total / turns});
}

// One hit of an attack, with whatever it leaves behind on a target it hurt.
void Strike(CombatState& state, Unit& aimedAt, int sourceId, const ActionSpec& action, double damage, CombatEvents& events)
{
    Unit* struck = &aimedAt;
    for (Unit& guard : state.units)
    {
        if (struck == &aimedAt && guard.id != aimedAt.id && guard.team == aimedAt.team && guard.standing && !guard.interposed &&
            Has(guard, PassiveKind::Interpose) && !aimedAt.spec.isConstruct && GapBetween(guard.body, aimedAt.body) <= 3.0)
        {
            guard.interposed = true;
            struck = &guard;
            events.push_back({CombatEventType::Reacted, guard.id, aimedAt.id, guard.body.feet, aimedAt.body.feet, damage});
        }
    }
    Unit& target = *struck;
    Unit* attacker = FindUnit(state, sourceId);
    bool fromAmbush = false;
    if (attacker != nullptr)
    {
        const Unit* challenger = FindUnit(state, attacker->challengedBy);
        damage *= challenger != nullptr ? 1.0 - PassiveValue(*challenger, PassiveKind::WeakenChallenged) : 1.0;
        damage *= 1.0 - attacker->weakened;
        const bool behind = IsBehind(target, *attacker, attacker->body.feet);
        fromAmbush = action.kind == ActionKind::Melee && (attacker->hidden || behind);
        if (behind && !target.lingering.empty())
        {
            damage *= 1.0 + PassiveValue(*attacker, PassiveKind::BleedBonus);
        }
        if (attacker->hidden && target.health <= target.spec.health * PassiveValue(*attacker, PassiveKind::Execute))
        {
            damage = std::max(damage, 10.0 * (target.health + target.shield));
        }
        damage *= target.exposedScale;
        if (target.analyzed > 0.0 && attacker->team != target.team)
        {
            damage *= 1.0 + target.analyzed;
            target.analysisUsed = true;
        }
        double vulnerable = 0.0;
        for (const LingeringDamage& effect : target.lingering)
        {
            const Unit* source = FindUnit(state, effect.sourceId);
            vulnerable = std::max(vulnerable, source != nullptr ? PassiveValue(*source, PassiveKind::LingerVulnerable) : 0.0);
        }
        damage *= 1.0 + vulnerable;
    }
    const Vec3 where = target.body.feet;
    const double lost = TakeHit(state, target, sourceId, action, damage, events);
    if (attacker != nullptr && lost > 0.0)
    {
        if (action.healSelfShare > 0.0 && attacker->standing)
        {
            Restore(*attacker, sourceId, lost * action.healSelfShare, events);
        }
        if (action.healAllyShare > 0.0)
        {
            Unit* neediest = nullptr;
            for (Unit& ally : state.units)
            {
                const bool counts = ally.standing && ally.team == attacker->team && !ally.spec.isConstruct && GapBetween(ally.body, attacker->body) <= 6.0;
                if (counts && (neediest == nullptr || ally.health / ally.spec.health < neediest->health / neediest->spec.health))
                {
                    neediest = &ally;
                }
            }
            if (neediest != nullptr)
            {
                Restore(*neediest, sourceId, lost * action.healAllyShare, events);
            }
        }
        for (Unit& near : state.units)
        {
            if (action.splashShare > 0.0 && near.id != target.id && near.team == target.team &&
                std::hypot(near.body.feet.x - where.x, near.body.feet.y - where.y) <= action.splashRadius)
            {
                LoseHealth(state, near, sourceId, lost * action.splashShare, ArmorAgainst(near, action), events, 1.0, action.damageType);
            }
        }
    }
    if (attacker != nullptr && target.standing && attacker->standing && Has(target, PassiveKind::Riposte) && !target.struckBack &&
        attacker->team != target.team)
    {
        target.struckBack = FreeAttack(state, target, *attacker, events);
    }
    if (lost <= 0.0 || !target.standing)
    {
        return;
    }
    if (action.weakenShare > 0.0)
    {
        target.weakened = std::min(kMostWeakened, target.weakened + action.weakenShare);
        target.weakenedBy = sourceId;
    }
    const double knockDown = attacker != nullptr && action.kind == ActionKind::Melee ? PassiveValue(*attacker, PassiveKind::KnockDown) : 0.0;
    const int dazes = std::max(action.dazes, knockDown > 0.0 && lost >= target.spec.health * knockDown ? 1 : 0);
    if (dazes > 0 && !target.wasDazed)
    {
        target.dazed = std::max(target.dazed, dazes);
        events.push_back({CombatEventType::Hindered, sourceId, target.id, where, where, static_cast<double>(dazes)});
    }
    if (fromAmbush && Has(*attacker, PassiveKind::AmbushBleed))
    {
        AddLingering(target, sourceId, lost * PassiveValue(*attacker, PassiveKind::AmbushBleed), 3, DamageType::Slash, events);
    }
    if (action.lingerShare > 0.0 && action.lingerTurns > 0)
    {
        AddLingering(target, sourceId, lost * action.lingerShare, action.lingerTurns,
            action.lingerType == DamageType::Plain ? action.damageType : action.lingerType, events);
    }
    const auto leaveMark = [&](DamageType type, double hurt)
    {
        switch (type)
        {
        case DamageType::Slash:
            if (target.spec.armor - target.armorLost < 1.0)
            {
                AddLingering(target, sourceId, hurt * kBleedShare, 2, DamageType::Slash, events);
            }
            break;
        case DamageType::Heat: AddLingering(target, sourceId, hurt * kBurnShare, 2, DamageType::Heat, events); break;
        case DamageType::Cold: ++target.chill; break;
        case DamageType::Electric:
            if (Unit* next = NearestStanding(state, where, target.team, kJumpDistance, target.id))
            {
                LoseHealth(state, *next, sourceId, damage * kJumpShare, 0.0, events, 0.5, DamageType::Electric);
            }
            break;
        case DamageType::Holy:
            if (attacker != nullptr)
            {
                if (Unit* ally = NearestStanding(state, attacker->body.feet, attacker->team, 6.0, attacker->id))
                {
                    ally->shield = std::max(ally->shield, std::min(ally->spec.health * kMostHolyShield, ally->shield + hurt * kHolyShieldShare));
                }
            }
            break;
        default: break;
        }
    };
    leaveMark(action.damageType, lost);
    if (action.extraDamage > 0.0)
    {
        const double more = LoseHealth(state, target, sourceId, action.extraDamage, 0.0, events, 1.0, action.extraType);
        if (!target.standing)
        {
            return;
        }
        if (more > 0.0)
        {
            leaveMark(action.extraType, more);
        }
    }
    if (action.aimPenalty > 1.0 || action.moveScale < 1.0)
    {
        Hinder(target, sourceId, action.aimPenalty, action.moveScale, events);
    }
}

void Expose(Unit& target, int sourceId, double scale)
{
    if (scale > target.exposedScale)
    {
        target.exposedScale = scale;
        target.exposedBy = sourceId;
    }
}

void EndAttack(CombatState& state, Unit& attacker, CombatEvents& events)
{
    for (Unit& other : state.units)
    {
        other.analyzed = other.analysisUsed ? 0.0 : other.analyzed;
        other.analysisUsed = false;
    }
    attacker.bonusDamage = attacker.bonusOwed;
    attacker.bonusOwed = 0.0;
    const bool stays = attacker.killedNow && Has(attacker, PassiveKind::StayHidden);
    attacker.killedNow = false;
    if (!stays)
    {
        Reveal(attacker, events);
    }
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
    const Unit* pusher = FindUnit(state, sourceId);
    const double harder = pusher != nullptr ? 1.0 + PassiveValue(*pusher, PassiveKind::Domino) : 1.0;
    const double damage = hit ? kPushCollisionDamage * harder : 0.0;
    events.push_back({CombatEventType::Pushed, sourceId, target.id, from, target.body.feet, damage});
    Unit* bumped = hit && hit->kind == HitKind::Creature && harder > 1.0 ? FindUnit(state, hit->id) : nullptr;
    LoseHealth(state, target, sourceId, damage, 0.0, events);
    if (bumped != nullptr && bumped->team != pusher->team)
    {
        LoseHealth(state, *bumped, sourceId, damage, 0.0, events);
    }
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
            HitCarriedShield(state, kFirstCarriedShieldId + struck.id, attacker.id, base * (action.damageType == DamageType::Blunt || action.damageType == DamageType::Plain ? kBashingVsCarriedShield : 1.0), events);
        }
        if (contact != MeleeContact::Body || !struck.standing)
        {
            continue;
        }
        const double damage = base * (IsBehind(struck, attacker, attacker.body.feet) ? action.behindScale : 1.0);
        const Vec3 offset = struck.body.feet - attacker.body.feet;
        const Vec3 direction = NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0});
        events.push_back({CombatEventType::CreatureHit, attacker.id, struck.id, attacker.body.feet, struck.body.feet, damage});
        Strike(state, struck, attacker.id, action, damage, events);
        Push(state, struck, attacker.id, direction, action.push, events);
    }
}

void FireAt(CombatState& state, Unit& shooter, const ActionSpec& action, int targetId, const Vec3& aimPoint, CombatEvents& events)
{
    shooter.streak = shooter.streakTarget == targetId ? shooter.streak + 1 : 0;
    shooter.streakTarget = targetId;
    ShotSpec shot = ShotFor(state, shooter, action, targetId);
    shot.damage *= 1.0 + action.streakShare * shooter.streak;
    bool wasHit = false;
    for (int i = 0; i < action.count; ++i)
    {
        Vec3 aim = aimPoint;
        ShotSpec flight = shot;
        CollisionWorld remaining; // only needed once a body has been pierced
        for (int body = 0; body <= action.pierces; ++body)
        {
            int struckId = kNoCreature;
            Vec3 ended;
            for (const CombatEvent& result : ResolveShot(body == 0 ? state.world : remaining, shooter.id, aim, flight, state.random))
            {
                events.push_back(result);
                ended = result.to;
                Unit* struck = result.type == CombatEventType::CreatureHit ? FindUnit(state, result.targetId) : nullptr;
                if (struck != nullptr)
                {
                    struckId = struck->id;
                    remaining = state.world;
                    Strike(state, *struck, shooter.id, action, shot.damage, events);
                }
                else if (result.type == CombatEventType::ObstacleHit)
                {
                    HitCarriedShield(state, result.targetId, shooter.id, shot.damage, events);
                }
            }
            if (struckId == kNoCreature)
            {
                break;
            }
            std::erase_if(remaining.creatures, [struckId](const Creature& creature) { return creature.id == struckId; });
            aim = ended;
            flight.coneHalfAngleDegrees = 0.0; // straight on
            wasHit = wasHit || struckId == targetId;
        }
    }
    // However many projectiles hit, they push once.
    if (Unit* target = FindUnit(state, targetId); wasHit && target != nullptr)
    {
        const Vec3 offset = target->body.feet - shooter.body.feet;
        Push(state, *target, shooter.id, NormalizeOr({offset.x, offset.y, 0.0}, {1.0, 0.0, 0.0}), action.push, events);
    }
}

// Attacks with the first main weapon or cantrip that reaches, without paying for it.
bool FreeAttack(CombatState& state, Unit& unit, Unit& target, CombatEvents& events)
{
    if (!unit.standing || !IsTargetable(target, unit.team))
    {
        return false;
    }
    for (const ActionSpec& action : unit.spec.actions)
    {
        if (action.cost != 1 || action.oncePerTurn || action.deckSlot >= 0 || GapBetween(unit.body, target.body) > action.range)
        {
            continue;
        }
        if (action.kind == ActionKind::Melee && CheckMeleeContact(state, unit.body, target.body) != MeleeContact::Blocked)
        {
            ActionSpec single = action;
            single.arcDegrees = 0.0;
            Face(state, unit, FacingToward(unit.body.feet, target.body.feet));
            SwingAt(state, unit, single, target.id, events);
            EndAttack(state, unit, events);
            return true;
        }
        const std::optional<AimSolution> aim = action.kind == ActionKind::Projectile || action.kind == ActionKind::Mind
            ? FindAimPoint(state.world, unit.id, target.id)
            : std::optional<AimSolution>{};
        if (aim)
        {
            Face(state, unit, FacingToward(unit.body.feet, target.body.feet));
            if (action.kind == ActionKind::Mind)
            {
                Strike(state, target, unit.id, action, HitDamage(unit, action), events);
            }
            else
            {
                FireAt(state, unit, action, target.id, aim->point, events);
            }
            EndAttack(state, unit, events);
            return true;
        }
    }
    return false;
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
        if (unit.challengedBy == ownerId && --unit.challengeRounds <= 0)
        {
            unit.challengedBy = kNoCreature;
        }
        if (unit.weakenedBy == ownerId)
        {
            unit.weakenedBy = kNoCreature;
            unit.weakened = 0.0;
        }
        if (unit.analyzedBy == ownerId)
        {
            unit.analyzedBy = kNoCreature;
            unit.analyzed = 0.0;
        }
        if (unit.exposedBy == ownerId)
        {
            unit.exposedBy = kNoCreature;
            unit.exposedScale = 1.0;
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
    const bool isPoisoned = std::any_of(target.lingering.begin(), target.lingering.end(),
        [](const LingeringDamage& effect) { return effect.type == DamageType::Poison; });
    const double gained = std::min(isPoisoned ? amount * 0.5 : amount, target.spec.health - target.health);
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

// Fragments fly out from the middle of a blast. Bodies and cover stop them, so whoever stands close catches more.
void ThrowFragments(CombatState& state, int sourceId, const ActionSpec& action, const Vec3& origin, CombatEvents& events)
{
    ActionSpec fragment = action;
    fragment.damage = action.damage * action.fragmentShare;
    fragment.fragments = 0;
    fragment.push = 0.0;
    fragment.dazes = 0;
    fragment.aimPenalty = 1.0;
    fragment.moveScale = 1.0;
    fragment.weakenShare = 0.0;
    fragment.extraDamage = 0.0;

    // Whoever stands right on it has already taken the blast, and would catch every fragment.
    CollisionWorld world = state.world;
    std::erase_if(world.creatures, [&](const Creature& creature)
    {
        return std::hypot(creature.feet.x - origin.x, creature.feet.y - origin.y) <= creature.radius || (action.aroundUser && creature.id == sourceId);
    });
    const double turned = state.random.NextUnit();
    for (int i = 0; i < action.fragments; ++i)
    {
        const double angle = 2.0 * kPi * (i + turned + 0.8 * (state.random.NextUnit() - 0.5)) / action.fragments;
        const double climb = 0.25 * state.random.NextUnit();
        const Vec3 direction = NormalizeOr({std::cos(angle), std::sin(angle), climb}, {1.0, 0.0, 0.0});
        const std::optional<SweepHit> hit = SweepSphere(world, origin, direction, kFragmentRange, 0.02, action.aroundUser ? sourceId : kNoCreature);
        const Vec3 end = hit ? hit->position : origin + direction * kFragmentRange;
        events.push_back({CombatEventType::ShotFired, sourceId, kNoCreature, origin, end, 0.0});
        Unit* struck = hit && hit->kind == HitKind::Creature ? FindUnit(state, hit->id) : nullptr;
        if (struck != nullptr)
        {
            events.push_back({CombatEventType::CreatureHit, sourceId, struck->id, origin, end, fragment.damage});
            Strike(state, *struck, sourceId, fragment, fragment.damage, events);
            if (!struck->standing)
            {
                std::erase_if(world.creatures, [struck](const Creature& creature) { return creature.id == struck->id; });
            }
        }
        else if (hit)
        {
            events.push_back({CombatEventType::ObstacleHit, sourceId, hit->id, origin, end, 0.0});
            HitCarriedShield(state, hit->id, sourceId, fragment.damage, events);
        }
        else
        {
            events.push_back({CombatEventType::ShotMissed, sourceId, kNoCreature, origin, end, 0.0});
        }
    }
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
        if (!unit.standing || away > action.radius || (action.aroundUser && unit.id == sourceId))
        {
            continue;
        }
        const Vec3 offset = unit.body.feet + Vec3{0.0, 0.0, 1.0} - origin;
        const std::optional<SweepHit> blocked = SweepSphere(cover, origin, NormalizeOr(offset, {0.0, 0.0, 1.0}), Length(offset), 0.0,
            action.aroundUser ? sourceId : kNoCreature); // the user's own shield isn't in the way
        if (blocked)
        {
            HitCarriedShield(state, blocked->id, sourceId, damage, events);
            continue;
        }
        events.push_back({CombatEventType::CreatureHit, sourceId, unit.id, center, unit.body.feet, damage});
        Strike(state, unit, sourceId, action, damage, events);
        // Away from the middle, or toward it when the push is negative. Nobody is dragged past the middle.
        const Vec3 outward{unit.body.feet.x - center.x, unit.body.feet.y - center.y, 0.0};
        const double meters = action.push < 0.0 ? std::min(-action.push, Length(outward)) : action.push;
        Push(state, unit, sourceId, NormalizeOr(outward, {1.0, 0.0, 0.0}) * (action.push < 0.0 ? -1.0 : 1.0), meters, events);
    }
    if (action.fragments > 0)
    {
        ThrowFragments(state, sourceId, action, origin, events);
    }
}
}

double PassiveValue(const Unit& unit, PassiveKind kind)
{
    double total = 0.0;
    for (const PassiveSpec& passive : unit.spec.passives)
    {
        total += passive.kind == kind ? passive.value : 0.0;
    }
    return total;
}

namespace
{
// Everyone this heal reaches, however little they need it.
bool HealsAlly(const Unit& healer, const ActionSpec& action, const Unit& ally, int targetId)
{
    const double reach = action.radius > 0.0 ? action.radius : action.range;
    return ally.standing && ally.team == healer.team && !ally.spec.isConstruct && ally.health < ally.spec.health &&
        (action.radius > 0.0 || ally.id == targetId) && (ally.id == healer.id || GapBetween(healer.body, ally.body) <= reach);
}

void HealAll(CombatState& state, const Unit& healer, const ActionSpec& action, int targetId, CombatEvents& events)
{
    for (Unit& ally : state.units)
    {
        if (HealsAlly(healer, action, ally, targetId))
        {
            const double missing = ally.spec.health - ally.health;
            Restore(ally, healer.id, action.amount, events);
            ally.bonusDamage = std::max(ally.bonusDamage, action.alsoEmpowers);
            const double cap = ally.spec.health * PassiveValue(healer, PassiveKind::Overheal);
            ally.shield = std::max(ally.shield, std::min(cap, ally.shield + std::max(0.0, action.amount - missing)));
        }
    }
}
}

const Unit* StandingSummon(const CombatState& state, int unitId)
{
    const auto found = std::find_if(state.units.begin(), state.units.end(),
        [unitId](const Unit& other) { return other.summonerId == unitId && other.standing; });
    return found != state.units.end() ? &*found : nullptr;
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

namespace
{
bool WillOverchannel(const Unit& unit, const ActionSpec& action)
{
    return action.tag == "cantrip" && !unit.overchanneled && Has(unit, PassiveKind::Overchannel) &&
        unit.health > unit.spec.health * 0.3;
}
}

double HitDamage(const Unit& attacker, const ActionSpec& action)
{
    double scale = attacker.ambushScale;
    if (!attacker.spec.passives.empty())
    {
        const double missing = 1.0 - attacker.health / attacker.spec.health;
        scale *= 1.0 + PassiveValue(attacker, PassiveKind::KillStack) * std::min(attacker.kills, 4);
        scale *= 1.0 + PassiveValue(attacker, PassiveKind::Pain) * missing * 10.0;
        scale *= WillOverchannel(attacker, action) ? 1.0 + PassiveValue(attacker, PassiveKind::Overchannel) : 1.0;
    }
    return action.damage * scale + attacker.bonusDamage / action.count;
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
        [](const ActionSpec& action) { return action.kind == ActionKind::Melee && action.cost == 1 && action.deckSlot < 0; });
    return swing != unit.spec.actions.end() ? &*swing : nullptr;
}

bool IsPhysical(DamageType type)
{
    return type == DamageType::Plain || type == DamageType::Slash || type == DamageType::Pierce || type == DamageType::Blunt;
}

double DamageAfterDefenses(const Unit& target, const ActionSpec& action, double damage)
{
    damage *= target.exposedScale * (1.0 + target.analyzed);
    const bool isMind = action.kind == ActionKind::Mind;
    const bool isElectric = action.damageType == DamageType::Electric;
    // Damage that wears a shield down counts too, and twice where it wears it down twice as fast.
    const double shieldShare = action.absorbedShare * (isElectric ? 0.5 : 1.0);
    const double onShield = isMind ? 0.0 : std::min(target.shield * shieldShare, damage);
    const double past = damage - onShield;
    const double armor = ArmorAgainst(target, action);
    const double hurt = std::max(past - armor, past * kArmorAlwaysLetsThrough) *
        std::max(0.0, 1.0 - target.spec.resist[static_cast<std::size_t>(action.damageType)]);
    double later = action.damageType == DamageType::Heat ? kBurnShare : 0.0;
    const DamageType lingerType = action.lingerType == DamageType::Plain ? action.damageType : action.lingerType;
    const bool lingers = target.spec.isLiving || !(lingerType == DamageType::Poison || IsPhysical(lingerType));
    later += lingers ? action.lingerShare * std::max(0.0, 1.0 - target.spec.resist[static_cast<std::size_t>(lingerType)]) : 0.0;
    const double extra = hurt > 0.0 ? action.extraDamage * std::max(0.0, 1.0 - target.spec.resist[static_cast<std::size_t>(action.extraType)]) : 0.0;
    return (shieldShare > 0.0 ? onShield / shieldShare : 0.0) + hurt * (1.0 + later) + extra;
}

bool IsBehind(const Unit& target, const Unit& attacker, const Vec3& attackerFeet)
{
    const double least = PassiveValue(attacker, PassiveKind::FlankWide) > 0.0 ? 60.0 : 110.0;
    return DegreesBetween(target.facingDegrees, FacingToward(target.body.feet, attackerFeet)) > least;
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
            if (action.kind != ActionKind::Heal || !healer.standing || action.deckSlot >= 0) // a card is kept for later instead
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
        if (!CanUseAction(state, unit, i) || gap > option.range || option.deckSlot >= 0) // nobody is forced to spend a card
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

namespace
{
// A drawn card becomes one more action that can be used once. It is worked out now, from the gear and stats of the moment.
void DrawCard(Unit& unit, CombatEvents* events)
{
    if (unit.drawPile.empty())
    {
        return;
    }
    const int slot = unit.drawPile.back();
    unit.drawPile.pop_back();
    ActionSpec action = MakeCardAction(*unit.spec.deck->cards[static_cast<std::size_t>(slot)], unit.spec);
    action.deckSlot = slot;
    unit.spec.actions.push_back(std::move(action));
    unit.usesSpent.push_back(0);
    unit.readyOnTurn.push_back(0);
    if (events != nullptr)
    {
        events->push_back({CombatEventType::CardDrawn, unit.id, unit.id, unit.body.feet, unit.body.feet,
            static_cast<double>(unit.spec.actions.size() - 1)});
    }
}

void ShuffleAndDeal(CombatState& state, std::uint64_t seed)
{
    RandomStream random(seed, StreamId::Deck);
    for (Unit& unit : state.units)
    {
        const std::size_t size = unit.spec.deck != nullptr ? unit.spec.deck->cards.size() : 0;
        for (int slot = 0; slot < static_cast<int>(size); ++slot)
        {
            if (std::find(unit.spec.spentCards.begin(), unit.spec.spentCards.end(), slot) == unit.spec.spentCards.end())
            {
                unit.drawPile.push_back(slot);
            }
        }
        for (std::size_t i = unit.drawPile.size(); i > 1; --i)
        {
            std::swap(unit.drawPile[i - 1], unit.drawPile[static_cast<std::size_t>(random.NextUnit() * static_cast<double>(i))]);
        }
        // One found card is always in the opening hand, or a new find would hardly ever turn up.
        const auto found = std::find_if(unit.drawPile.rbegin(), unit.drawPile.rend(),
            [&unit](int slot) { return unit.spec.deck->cards[static_cast<std::size_t>(slot)]->power > kStarterPower; });
        if (found != unit.drawPile.rend())
        {
            std::iter_swap(found, unit.drawPile.rbegin());
        }
        for (int i = 0; i < kStartingHand; ++i)
        {
            DrawCard(unit, nullptr);
        }
    }
}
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

    for (Unit& unit : state.units)
    {
        unit.shield = std::max(unit.shield + unit.spec.energyShield, unit.spec.health * PassiveValue(unit, PassiveKind::StartShield));
        for (Unit& ally : state.units)
        {
            const double given = ally.team == unit.team ? PassiveValue(unit, PassiveKind::StartShieldAllies) : 0.0;
            ally.shield = std::max(ally.shield, ally.spec.health * given);
        }
    }

    // Constructs get their place now, so nothing is added to the unit list in the middle of a turn.
    const std::size_t summoners = state.units.size();
    for (std::size_t u = 0; u < summoners; ++u)
    {
        std::vector<std::shared_ptr<const UnitSpec>> summons;
        const auto add = [&summons](const std::shared_ptr<const UnitSpec>& spec)
        {
            const bool isNew = spec != nullptr && std::none_of(summons.begin(), summons.end(), [&spec](const auto& other) { return other->id == spec->id; });
            if (isNew)
            {
                summons.push_back(spec);
            }
        };
        for (const ActionSpec& action : state.units[u].spec.actions)
        {
            add(action.summonSpec);
        }
        if (state.units[u].spec.deck != nullptr)
        {
            for (const std::shared_ptr<const CardSpec>& card : state.units[u].spec.deck->cards)
            {
                add(card->action.summonSpec);
            }
        }
        for (const std::shared_ptr<const UnitSpec>& spec : summons)
        {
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
    ShuffleAndDeal(state, seed);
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
                unit.extraReactions = static_cast<int>(PassiveValue(unit, PassiveKind::ExtraReaction));
                unit.struckBack = false;
                unit.interposed = false;
            }
        }
        Unit& unit = *FindUnit(state, state.turnOrder[static_cast<std::size_t>(state.turnIndex)]);
        // Effects that last until the owner's next turn end on time even if the owner has fallen.
        EndEffectsOwnedBy(state, unit.id, events);
        if (!unit.standing)
        {
            continue;
        }
        ++unit.turnsTaken;
        unit.actionPoints = unit.spec.actionPoints + unit.pointsOwed;
        unit.bonusDamage = std::max(unit.bonusDamage, unit.bonusOwed);
        unit.bonusOwed = 0.0;
        unit.pointsOwed = 0;
        unit.movementLeft = unit.spec.moveMeters * unit.moveScale;
        unit.actionsUsed.clear();
        unit.hasAttacked = false;
        unit.pointReturned = false;
        unit.overchanneled = false;
        unit.killedNow = false;
        unit.actionPoints += unit.turnsTaken == 1 ? static_cast<int>(PassiveValue(unit, PassiveKind::StartPoint)) : 0;
        unit.movementLeft *= 1.0 - kChillPerHit * std::min(unit.chill, kHitsToFreeze);
        if (unit.chill >= kHitsToFreeze && !unit.wasDazed)
        {
            unit.dazed = std::max(unit.dazed, 1);
        }
        unit.chill = 0;
        unit.actionPoints = std::max(0, unit.actionPoints - unit.dazed);
        unit.wasDazed = unit.dazed > 0;
        unit.dazed = 0;
        if (Has(unit, PassiveKind::ShieldRegen))
        {
            const double most = unit.spec.health * PassiveValue(unit, PassiveKind::StartShield);
            unit.shield = std::max(unit.shield, std::min(most, unit.shield + unit.spec.health * PassiveValue(unit, PassiveKind::ShieldRegen)));
        }
        unit.streak = 0;
        unit.streakTarget = kNoCreature;
        events.push_back({CombatEventType::TurnStarted, unit.id, unit.id, unit.body.feet, unit.body.feet, 0.0});
        if (unit.turnsTaken > 1 && unit.turnsTaken % kTurnsPerDraw == 1)
        {
            DrawCard(unit, &events);
        }
        for (const HazardArea& hazard : state.hazards)
        {
            if (IsInside(hazard, unit.body.feet))
            {
                LoseHealth(state, unit, hazard.ownerId, hazard.damage, 0.0, events, 1.0, hazard.type);
            }
        }
        const std::vector<LingeringDamage> lingering = unit.lingering; // the unit may fall partway through
        for (const LingeringDamage& effect : lingering)
        {
            LoseHealth(state, unit, effect.sourceId, effect.damage, 0.0, events, effect.type == DamageType::Poison ? 0.0 : 1.0, effect.type);
        }
        for (LingeringDamage& effect : unit.lingering)
        {
            --effect.turnsLeft;
        }
        std::erase_if(unit.lingering, [](const LingeringDamage& effect) { return effect.turnsLeft <= 0; });
        if (unit.standing)
        {
            if (unit.maintainedTurns > 0)
            {
                --unit.maintainedTurns;
                HealAll(state, unit, unit.spec.actions[static_cast<std::size_t>(unit.maintained)], unit.id, events);
            }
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
    return action.blocked.empty() && unit.actionPoints >= action.cost && !(action.oncePerTurn && used) && !spent && !recharging &&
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
    bool stopped = false;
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
        SpendReaction(watcher);
        ActionSpec single = *swing;
        single.arcDegrees = 0.0;
        single.push = 0.0;
        events.push_back({CombatEventType::Reacted, watcher.id, unitId, watcher.body.feet, unit->body.feet, 0.0});
        Face(state, watcher, FacingToward(watcher.body.feet, unit->body.feet));
        SwingAt(state, watcher, single, unitId, events);
        EndAttack(state, watcher, events);
        if (Has(watcher, PassiveKind::StopMovement))
        {
            unit->movementLeft = 0.0;
        }
        if (!unit->standing || Has(watcher, PassiveKind::StopMovement))
        {
            stopped = true;
            path.points = CutPath(path.points, walked); // it got no further than this
            break;
        }
    }
    if (!stopped)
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
            LoseHealth(state, *unit, hazard.ownerId, hazard.damage, 0.0, events, 1.0, hazard.type);
        }
    }
    for (Unit& watcher : state.units)
    {
        if (watcher.team != unit->team && watcher.standing && !watcher.hidden && watcher.reactionReady && unit->standing &&
            Has(watcher, PassiveKind::Overwatch) && FreeAttack(state, watcher, *unit, events))
        {
            SpendReaction(watcher);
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

std::vector<int> SpentCards(const Unit& unit)
{
    std::vector<int> spent = unit.spec.spentCards;
    for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
    {
        if (unit.spec.actions[i].deckSlot >= 0 && unit.usesSpent[i] > 0)
        {
            spent.push_back(unit.spec.actions[i].deckSlot);
        }
    }
    return spent;
}

std::optional<Vec3> FindChargeSpot(const CombatState& state, const Unit& unit, const ActionSpec& action, const Unit& target)
{
    if (action.charge <= 0.0 || GapBetween(unit.body, target.body) > action.charge + action.range)
    {
        return std::nullopt;
    }
    const WalkMap map(state.world, state.bounds, unit.id, action.charge);
    const double away = unit.body.radius + target.body.radius + std::min(0.35, action.range * 0.5);
    std::optional<Vec3> best;
    double shortest = 1e9;
    for (int i = 0; i < 16; ++i)
    {
        const double angle = i * kPi / 8.0;
        Creature there = unit.body;
        there.feet = target.body.feet + Vec3{std::cos(angle) * away, std::sin(angle) * away, 0.0};
        const WalkPath path = map.PathTo(there.feet);
        if (path.points.size() >= 2 && path.length < shortest && CheckMeleeContact(state, there, target.body) != MeleeContact::Blocked)
        {
            shortest = path.length;
            best = there.feet;
        }
    }
    return best;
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
    const bool overchannels = WillOverchannel(*unit, action);
    const auto pay = [&]
    {
        events.push_back({CombatEventType::ActionUsed, unitId, target.unitId, unit->body.feet, target.point, static_cast<double>(actionIndex)});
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
        FireAt(state, *unit, action, target.unitId, target.point, events);
        EndAttack(state, *unit, events);
        if (overchannels)
        {
            unit->overchanneled = true;
            LoseHealth(state, *unit, unitId, unit->spec.health * kOverchannelCost, 0.0, events);
        }
        return true;
    }
    case ActionKind::Melee:
    {
        if (targetUnit == nullptr || !targetUnit->standing || targetUnit == unit)
        {
            return false;
        }
        const auto canStrike = [&]
        {
            return GapBetween(unit->body, targetUnit->body) <= action.range &&
                CheckMeleeContact(state, unit->body, targetUnit->body) != MeleeContact::Blocked;
        };
        const std::optional<Vec3> chargeTo = canStrike() ? std::nullopt : FindChargeSpot(state, *unit, action, *targetUnit);
        if (!canStrike() && !chargeTo)
        {
            return false;
        }
        pay();
        if (chargeTo)
        {
            const double kept = unit->movementLeft;
            unit->movementLeft = action.charge;
            MoveUnit(state, unitId, *chargeTo, events);
            unit->movementLeft = kept;
            if (!unit->standing || !targetUnit->standing || !canStrike())
            {
                EndAttack(state, *unit, events);
                return true; // stopped on the way
            }
        }
        faceTarget(targetUnit->body.feet);
        SwingAt(state, *unit, action, targetUnit->id, events);
        EndAttack(state, *unit, events);
        if (overchannels)
        {
            unit->overchanneled = true;
            LoseHealth(state, *unit, unitId, unit->spec.health * kOverchannelCost, 0.0, events);
        }
        return true;
    }
    case ActionKind::Mind:
    case ActionKind::Shove:
    {
        if (action.everyoneSeen)
        {
            std::vector<int> seen;
            for (const Unit& other : state.units)
            {
                if (other.team != unit->team && IsTargetable(other, unit->team) && GapBetween(unit->body, other.body) <= action.range &&
                    FindAimPoint(state.world, unitId, other.id))
                {
                    seen.push_back(other.id);
                }
            }
            if (seen.empty())
            {
                return false;
            }
            pay();
            const double damage = HitDamage(*unit, action);
            for (const int seenId : seen)
            {
                Unit& other = *FindUnit(state, seenId);
                if (other.standing)
                {
                    events.push_back({CombatEventType::CreatureHit, unitId, seenId, unit->body.feet, other.body.feet, damage});
                    Strike(state, other, unitId, action, damage, events);
                }
            }
            EndAttack(state, *unit, events);
            return true;
        }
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
        EndAttack(state, *unit, events);
        if (action.turnsTarget && targetUnit->standing)
        {
            if (Unit* neighbor = NearestStanding(state, targetUnit->body.feet, targetUnit->team, 60.0, targetUnit->id))
            {
                const double before = neighbor->health;
                if (FreeAttack(state, *targetUnit, *neighbor, events) && neighbor->health < before)
                {
                    std::erase_if(neighbor->hurtBy, [unitId](const Injury& injury) { return injury.sourceId == unitId; });
                    neighbor->hurtBy.push_back({unitId, state.round}); // the credit is the user's
                }
            }
        }
        if (overchannels)
        {
            unit->overchanneled = true;
            LoseHealth(state, *unit, unitId, unit->spec.health * kOverchannelCost, 0.0, events);
        }
        return true;
    }
    case ActionKind::Blast:
    {
        const Vec3 aimed = action.aroundUser ? unit->body.feet : Vec3{target.point.x, target.point.y, unit->body.feet.z};
        if (Length(aimed - unit->body.feet) > action.range)
        {
            return false;
        }
        pay();
        if (!action.aroundUser)
        {
            faceTarget(aimed);
        }
        const Vec3 landing = action.aroundUser ? aimed : ScatterLanding(state, *unit, action, aimed);
        const Unit* summon = action.shattersSummon ? StandingSummon(state, unitId) : nullptr;
        const std::optional<Vec3> second = summon != nullptr ? std::optional<Vec3>(summon->body.feet) : std::nullopt;
        if (summon != nullptr)
        {
            TakeDown(state, *FindUnit(state, summon->id), unitId, events); // before the first blast can hurt it
        }
        const double damage = HitDamage(*unit, action);
        Explode(state, unitId, action, landing, damage, events);
        if (second)
        {
            Explode(state, unitId, action, *second, damage, events);
        }
        EndAttack(state, *unit, events);
        if (overchannels)
        {
            unit->overchanneled = true;
            LoseHealth(state, *unit, unitId, unit->spec.health * kOverchannelCost, 0.0, events);
        }
        return true;
    }
    case ActionKind::Shield:
        if (action.radius <= 0.0 && (targetUnit == nullptr || !targetUnit->standing || targetUnit->team != unit->team ||
                (targetUnit != unit && GapBetween(unit->body, targetUnit->body) > action.range)))
        {
            return false;
        }
        pay();
        for (Unit& ally : state.units)
        {
            const bool reached = action.radius > 0.0
                ? ally.team == unit->team && (ally.id == unitId || GapBetween(unit->body, ally.body) <= action.radius)
                : ally.id == target.unitId;
            if (ally.standing && reached)
            {
                ally.shield = std::max(ally.shield, action.amount); // shields refresh, they don't stack
                ally.bonusDamage = std::max(ally.bonusDamage, action.alsoEmpowers);
                events.push_back({CombatEventType::Shielded, unitId, ally.id, unit->body.feet, ally.body.feet, action.amount});
            }
        }
        return true;
    case ActionKind::Mark:
        if (targetUnit == nullptr || !IsTargetable(*targetUnit, unit->team) || targetUnit->team == unit->team ||
            GapBetween(unit->body, targetUnit->body) > action.range || !FindAimPoint(state.world, unitId, targetUnit->id))
        {
            return false;
        }
        pay();
        targetUnit->markedBy = unitId;
        Expose(*targetUnit, unitId, action.exposeScale);
        events.push_back({CombatEventType::Marked, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, 0.0});
        return true;
    case ActionKind::Analyze:
        if (targetUnit == nullptr || !IsTargetable(*targetUnit, unit->team) || targetUnit->team == unit->team ||
            GapBetween(unit->body, targetUnit->body) > action.range || !FindAimPoint(state.world, unitId, targetUnit->id))
        {
            return false;
        }
        pay();
        targetUnit->analyzed = std::max(targetUnit->analyzed, action.amount);
        targetUnit->analyzedBy = unitId;
        events.push_back({CombatEventType::Analyzed, unitId, targetUnit->id, unit->body.feet, targetUnit->body.feet, action.amount});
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
        state.hazards.push_back({unitId, {target.point.x, target.point.y, unit->body.feet.z}, action.radius, action.damage, action.rounds, action.damageType});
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
        if (action.amount > 0.0)
        {
            unit->shield = std::max(unit->shield, action.amount);
            events.push_back({CombatEventType::Shielded, unitId, unitId, unit->body.feet, unit->body.feet, action.amount});
        }
        for (Unit& other : state.units)
        {
            if (other.standing && other.team != unit->team && GapBetween(unit->body, other.body) <= action.radius)
            {
                other.challengedBy = unitId;
                other.challengeRounds = 1 + static_cast<int>(PassiveValue(*unit, PassiveKind::LongChallenge));
                events.push_back({CombatEventType::Challenged, unitId, other.id, unit->body.feet, other.body.feet, 0.0});
            }
        }
        return true;
    case ActionKind::Heal:
    {
        if (std::none_of(state.units.begin(), state.units.end(), [&](const Unit& ally) { return HealsAlly(*unit, action, ally, target.unitId); }))
        {
            return false;
        }
        pay();
        HealAll(state, *unit, action, target.unitId, events);
        if (action.repeats > 0)
        {
            unit->maintained = static_cast<int>(actionIndex); // one at a time
            unit->maintainedTurns = action.repeats;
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
                Expose(other, unitId, action.exposeScale);
                if (action.drawsFire)
                {
                    other.challengedBy = unitId;
                    other.challengeRounds = 1 + static_cast<int>(PassiveValue(*unit, PassiveKind::LongChallenge));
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
        const Vec3 center = targetUnit->body.feet;
        for (Unit& other : state.units)
        {
            const bool near = std::hypot(other.body.feet.x - center.x, other.body.feet.y - center.y) <= action.radius;
            if (!other.standing || other.team == unit->team || (other.id != target.unitId && !near))
            {
                continue;
            }
            double total = 0.0;
            for (const LingeringDamage& effect : other.lingering)
            {
                total += effect.damage;
            }
            LoseHealth(state, other, unitId, total * (action.amount > 0.0 ? action.amount : 1.0), 0.0, events, 0.0, DamageType::Poison);
        }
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
