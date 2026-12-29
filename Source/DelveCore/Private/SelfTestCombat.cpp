#include "SelfTestContext.h"

#include "DelveCore/AutoFight.h"
#include "DelveCore/Combat.h"
#include "DelveCore/WalkMap.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace delve
{
namespace
{
AimTuning PerfectAim()
{
    return {0.0, 10.0, 0.0, 0.0, 0.0};
}

ActionSpec MakeAction(ActionKind kind, double range, double damage)
{
    ActionSpec action;
    action.id = "test";
    action.kind = kind;
    action.range = range;
    action.damage = damage;
    return action;
}

UnitSpec MakeUnit(double initiative, std::vector<ActionSpec> actions)
{
    UnitSpec unit;
    unit.id = "test";
    unit.health = 30.0;
    unit.moveMeters = 6.0;
    unit.initiative = initiative;
    unit.actionPoints = 3;
    unit.canBeHelpedUp = true;
    unit.actions = std::move(actions);
    return unit;
}

// An empty 20 by 10 m room. Units stand where they're told.
Arena EmptyArena(std::vector<Vec3> party, std::vector<Vec3> enemies)
{
    Arena arena;
    arena.bounds = {0.0, 0.0, 20.0, 10.0};
    arena.obstacles.push_back({100, {10.0, 5.0, -0.1}, {10.0, 5.0, 0.1}});
    arena.partySpots = std::move(party);
    arena.enemySpots = std::move(enemies);
    return arena;
}

int CountEvents(const CombatEvents& events, CombatEventType type)
{
    return static_cast<int>(std::count_if(events.begin(), events.end(), [type](const CombatEvent& e) { return e.type == type; }));
}

void WalkingGoesAroundWalls(TestContext& test)
{
    CollisionWorld world;
    world.creatures.push_back({1, 0, {2.0, 5.0, 0.0}});
    world.obstacles.push_back({1, {5.0, 5.0, 1.0}, {0.2, 3.0, 1.0}});
    world.obstacles.push_back({2, {2.0, 8.0, 0.1}, {1.0, 0.2, 0.1}}); // 20 cm step, low enough to walk over
    const WalkBounds bounds{0.0, 0.0, 20.0, 10.0};
    const Vec3 behindWall{8.0, 5.0, 0.0};

    test.IsTrue(!WalkMap(world, bounds, 1, 6.5).CanReach(behindWall), "6.5 m isn't enough to walk around the wall");
    const WalkPath path = WalkMap(world, bounds, 1, 20.0).PathTo(behindWall);
    test.IsTrue(path.points.size() >= 3, "the path has at least one corner");
    // Shortest possible: straight to the wall's corner plus the body's radius, then straight on.
    const double shortest = std::hypot(2.8, 3.35) + 0.4 + std::hypot(2.8, 3.35);
    test.IsTrue(path.length >= shortest - 0.2 && path.length <= shortest + 0.6,
        "path length is close to the shortest possible, got " + std::to_string(path.length));

    for (std::size_t i = 0; i + 1 < path.points.size(); ++i)
    {
        const Vec3 offset = path.points[i + 1] - path.points[i];
        const auto hit = SweepSphere(world, path.points[i] + Vec3{0.0, 0.0, 1.0}, NormalizeOr(offset, {1.0, 0.0, 0.0}),
            Length(offset), 0.25, 1);
        test.IsTrue(!hit, "the path doesn't cut through the wall");
    }
    const WalkPath overStep = WalkMap(world, bounds, 1, 20.0).PathTo({2.0, 9.0, 0.0});
    test.IsNear(overStep.length, 4.0, 0.3, "a low step is walked straight over");
    test.IsTrue(!WalkMap(world, bounds, 1, 20.0).CanReach({25.0, 5.0, 0.0}), "nobody walks out of the room");
}

void MovementIsSpent(TestContext& test)
{
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{15.0, 5.0, 0.0}}), {MakeUnit(10, {})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    test.IsTrue(StartNextTurn(state, events) == 1, "the highest initiative goes first");
    test.IsTrue(MoveUnit(state, 1, {6.0, 5.0, 0.0}, events), "a 4 m move is allowed");
    test.IsNear(FindUnit(state, 1)->movementLeft, 2.0, 0.3, "movement left after 4 of 6 m");
    test.IsTrue(!MoveUnit(state, 1, {10.0, 5.0, 0.0}, events), "a move beyond what is left is refused");
    test.IsNear(FindCreature(state.world, 1)->feet.x, 6.0, 0.2, "the collision body moved too");
    StartNextTurn(state, events);
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 1)->movementLeft, 6.0, 0.0, "movement refills on the next turn");
}

void ActionPointsLimitActions(TestContext& test)
{
    ActionSpec once = MakeAction(ActionKind::Projectile, 30.0, 1.0);
    once.oncePerTurn = true;
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 2.0), once})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    const ActionTarget target{2, {10.0, 5.0, 0.9}};
    test.IsTrue(UseAction(state, 1, 1, target, events), "a once-per-turn action works once");
    test.IsTrue(!UseAction(state, 1, 1, target, events), "and not twice");
    test.IsTrue(UseAction(state, 1, 0, target, events) && UseAction(state, 1, 0, target, events), "two more action points");
    test.IsTrue(!UseAction(state, 1, 0, target, events), "no fourth action with 3 action points");
    test.IsNear(FindUnit(state, 2)->health, 25.0, 1e-9, "every hit took its damage");
}

void ShieldsAndReactionsReduceDamage(TestContext& test)
{
    UnitSpec target = MakeUnit(1, {});
    target.reactions = {{"dodge", ReactionKind::SelfProjectile, 4.0, 0.0}};
    UnitSpec medic = MakeUnit(0, {});
    medic.reactions = {{"cover", ReactionKind::SelfOrAlly, 3.0, 5.0}};
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}, {12.0, 8.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 10.0)})}, {target, medic}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    FindUnit(state, 2)->shield = 5.0;
    const ActionTarget aim{2, {10.0, 5.0, 0.9}};
    UseAction(state, 1, 0, aim, events);
    test.IsNear(FindUnit(state, 2)->health, 29.0, 1e-9, "10 damage, minus 4 for the reaction and 5 for the shield");
    UseAction(state, 1, 0, aim, events);
    test.IsNear(FindUnit(state, 2)->health, 22.0, 1e-9, "the ally reacts next, for 3");
    UseAction(state, 1, 0, aim, events);
    test.IsNear(FindUnit(state, 2)->health, 12.0, 1e-9, "each unit reacts once per round");
}

void MeleePushesIntoWalls(TestContext& test)
{
    ActionSpec blow = MakeAction(ActionKind::Melee, 0.8, 5.0);
    blow.push = 2.0;
    Arena arena = EmptyArena({{5.0, 5.0, 0.0}}, {{6.0, 5.0, 0.0}});
    CombatState open = StartCombat(arena, {MakeUnit(10, {blow})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(open, events);
    test.IsTrue(UseAction(open, 1, 0, {2, {}}, events), "an adjacent enemy is in reach");
    test.IsNear(FindUnit(open, 2)->body.feet.x, 8.0, 1e-9, "pushed 2 m in the open");
    test.IsNear(FindUnit(open, 2)->health, 25.0, 1e-9, "only the blow's damage in the open");
    test.IsTrue(!UseAction(open, 1, 0, {2, {}}, events), "2 m away is out of reach");

    arena.obstacles.push_back({5, {7.5, 5.0, 1.0}, {0.5, 2.0, 1.0}});
    CombatState walled = StartCombat(arena, {MakeUnit(10, {blow})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    StartNextTurn(walled, events);
    UseAction(walled, 1, 0, {2, {}}, events);
    const double x = FindUnit(walled, 2)->body.feet.x;
    test.IsTrue(x > 6.4 && x < 6.75, "the wall stops the push");
    test.IsNear(FindUnit(walled, 2)->health, 21.0, 1e-9, "hitting the wall adds damage");
}

void RaisedWallsBlockAndExpire(TestContext& test)
{
    ActionSpec raise = MakeAction(ActionKind::RaiseWall, 1.0, 0.0);
    raise.radius = 0.9;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{12.0, 5.0, 0.0}}), {MakeUnit(10, {raise})},
        {MakeUnit(1, {MakeAction(ActionKind::Projectile, 30.0, 10.0)})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(UseAction(state, 1, 0, {2, {12.0, 5.0, 0.0}}, events), "the wall goes up");
    StartNextTurn(state, events);
    UseAction(state, 2, 0, {1, {5.0, 5.0, 0.9}}, events);
    test.IsNear(FindUnit(state, 1)->health, 30.0, 0.0, "the wall stops the shot");
    StartNextTurn(state, events);
    test.IsTrue(state.walls.empty() && state.world.obstacles.size() == 1, "the wall drops on its owner's next turn");
}

void HazardsBurnOnTurnStartAndCrossing(TestContext& test)
{
    ActionSpec burn = MakeAction(ActionKind::Hazard, 15.0, 4.0);
    burn.radius = 1.0;
    burn.rounds = 2;
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}, {8.0, 5.0, 0.0}}), {MakeUnit(10, {burn})},
        {MakeUnit(5, {}), MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    UseAction(state, 1, 0, {2, {10.0, 5.0, 0.0}}, events);
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 2)->health, 26.0, 1e-9, "standing in fire at the start of a turn burns");
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 3)->health, 30.0, 0.0, "standing outside doesn't");
    test.IsTrue(MoveUnit(state, 3, {9.2, 5.1, 0.0}, events), "there is room beside the first enemy");
    test.IsNear(FindUnit(state, 3)->health, 26.0, 1e-9, "walking in burns");
    StartNextTurn(state, events);
    test.IsTrue(state.hazards.size() == 1, "still burning after one round");
    for (int i = 0; i < 3; ++i)
    {
        StartNextTurn(state, events);
    }
    test.IsTrue(state.hazards.empty(), "out after two rounds");
}

void DownedUnitsCanBeHelpedUp(TestContext& test)
{
    ActionSpec help = MakeAction(ActionKind::HelpUp, 0.8, 0.0);
    help.amount = 0.5;
    UnitSpec monster = MakeUnit(5, {MakeAction(ActionKind::Projectile, 30.0, 40.0)});
    monster.canBeHelpedUp = false;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}, {5.0, 6.0, 0.0}}, {{12.0, 5.0, 0.0}}),
        {MakeUnit(1, {}), MakeUnit(0, {help, MakeAction(ActionKind::Projectile, 30.0, 40.0)})}, {monster}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    UseAction(state, 3, 0, {1, {5.0, 5.0, 0.9}}, events);
    test.IsTrue(!FindUnit(state, 1)->standing && CountEvents(events, CombatEventType::Downed) == 1, "a party member goes down");
    test.IsTrue(FindCreature(state.world, 1) == nullptr, "and no longer blocks shots");
    test.IsTrue(StartNextTurn(state, events) == 2, "their turn is skipped");
    test.IsTrue(UseAction(state, 2, 0, {1, {}}, events), "an ally helps them up");
    test.IsNear(FindUnit(state, 1)->health, 15.0, 1e-9, "with half their health");
    test.IsTrue(!UseAction(state, 2, 0, {1, {}}, events), "someone standing can't be helped up");
    UseAction(state, 2, 1, {3, {12.0, 5.0, 0.9}}, events);
    test.IsTrue(CountEvents(events, CombatEventType::Died) == 1 && WinningTeam(state) == kPartyTeam, "enemies die, and the party wins");
}

void MarksHelpOnlyOneTeam(TestContext& test)
{
    AimTuning aim{4.0, 10.0, 0.0, 0.0, 45.0};
    const ActionSpec shoot = MakeAction(ActionKind::Projectile, 30.0, 1.0);
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}, {2.0, 7.0, 0.0}}, {{12.0, 5.0, 0.0}, {14.0, 8.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Mark, 40.0, 0.0)}), MakeUnit(9, {shoot})}, {MakeUnit(1, {}), MakeUnit(0, {shoot})}, aim, 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(UseAction(state, 1, 0, {3, {}}, events), "a visible enemy can be marked");
    test.IsNear(ShotFor(state, *FindUnit(state, 2), shoot, 3).coneHalfAngleDegrees, 2.0, 1e-9, "allies get half the cone");
    test.IsNear(ShotFor(state, *FindUnit(state, 4), shoot, 3).coneHalfAngleDegrees, 4.0, 1e-9, "the target's own side doesn't");
    for (int i = 0; i < 4; ++i)
    {
        StartNextTurn(state, events);
    }
    test.IsNear(ShotFor(state, *FindUnit(state, 2), shoot, 3).coneHalfAngleDegrees, 4.0, 1e-9, "the mark ends on the marker's next turn");
}

void CarriedShieldsCoverTheFront(TestContext& test)
{
    // The shooter stands in front of a shield bearer, who has an ally right behind.
    UnitSpec bearer = MakeUnit(1, {});
    bearer.carriedShieldHealth = 15.0;
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}, {11.2, 5.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 10.0)})}, {bearer, MakeUnit(0, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    const ActionTarget chest{2, {10.0, 5.0, 1.0}};
    test.IsNear(FindUnit(state, 2)->facingDegrees, 180.0, 1e-9, "enemies start facing the party");
    UseAction(state, 1, 0, chest, events);
    test.IsNear(FindUnit(state, 2)->health, 30.0, 0.0, "a shot at the front hits the shield");
    test.IsNear(FindUnit(state, 2)->carriedShieldHealth, 5.0, 1e-9, "and damages it");
    const auto aim = FindAimPoint(state.world, 1, 2);
    test.IsTrue(aim && aim->exposure < 0.5, "most of the bearer is covered");
    UseAction(state, 1, 0, chest, events);
    test.IsTrue(CountEvents(events, CombatEventType::CarriedShieldBroken) == 1, "a second hit breaks it");
    UseAction(state, 1, 0, chest, events);
    test.IsNear(FindUnit(state, 2)->health, 20.0, 1e-9, "a broken shield stops nothing");

    CombatState behind = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 10.0)})}, {bearer}, PerfectAim(), 1);
    StartNextTurn(behind, events);
    StartNextTurn(behind, events);
    test.IsTrue(TurnUnit(behind, 2, 0.0, events), "the bearer turns its back");
    test.IsNear(FindUnit(behind, 2)->movementLeft, 4.0, 1e-9, "a half turn costs 2 m");
    StartNextTurn(behind, events);
    UseAction(behind, 1, 0, chest, events);
    test.IsNear(FindUnit(behind, 2)->health, 20.0, 1e-9, "a shot in the back gets past the shield");
}

void ShieldsNeverBlockTheirOwner(TestContext& test)
{
    UnitSpec bearer = MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 10.0)});
    bearer.carriedShieldHealth = 50.0;
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}}), {bearer}, {MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    UseAction(state, 1, 0, {2, {10.0, 5.0, 0.9}}, events);
    test.IsNear(FindUnit(state, 2)->health, 20.0, 1e-9, "the bearer shoots past their own shield");
    test.IsTrue(MoveUnit(state, 1, {6.0, 5.0, 0.0}, events), "and walks forward with it");
    test.IsTrue(MoveUnit(state, 1, {6.0, 6.0, 0.0}, events, -90.0), "and picks a facing at the end of a move");
    test.IsNear(FindUnit(state, 1)->facingDegrees, -90.0, 1e-9, "which costs nothing extra");
    test.IsTrue(!TurnUnit(state, 1, 90.0, events), "a turn without enough movement left is refused");
}

void ArmorFavorsHeavyHits(TestContext& test)
{
    UnitSpec plated = MakeUnit(1, {});
    plated.armor = 2.0;
    ActionSpec pellets = MakeAction(ActionKind::Projectile, 30.0, 2.0);
    pellets.count = 5;
    CombatState state = StartCombat(EmptyArena({{2.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Projectile, 30.0, 10.0), pellets})}, {plated}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    const ActionTarget target{2, {10.0, 5.0, 0.9}};
    UseAction(state, 1, 0, target, events);
    test.IsNear(FindUnit(state, 2)->health, 22.0, 1e-9, "one 10-damage hit loses 2 to armor");
    UseAction(state, 1, 1, target, events);
    test.IsNear(FindUnit(state, 2)->health, 19.5, 1e-9, "five 2-damage pellets get only a quarter through");
}

void ChallengesForceAttacks(TestContext& test)
{
    ActionSpec challenge = MakeAction(ActionKind::Challenge, 0.0, 0.0);
    challenge.radius = 6.0;
    Arena arena = EmptyArena({{5.0, 5.0, 0.0}, {5.0, 7.0, 0.0}}, {{10.0, 5.0, 0.0}, {18.0, 5.0, 0.0}});
    const UnitSpec shooter = MakeUnit(5, {MakeAction(ActionKind::Projectile, 30.0, 5.0)});
    CombatState state = StartCombat(arena, {MakeUnit(10, {challenge}), MakeUnit(1, {})}, {shooter, shooter}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(UseAction(state, 1, 0, {1, {}}, events) && CountEvents(events, CombatEventType::Challenged) == 1, "only enemies in range are challenged");
    StartNextTurn(state, events);
    test.IsTrue(!UseAction(state, 3, 0, {2, {5.0, 7.0, 0.9}}, events), "a challenged enemy can't attack someone else");
    ActionSpec special = shooter.actions[0];
    special.ignoresChallenge = true;
    test.IsTrue(IsTargetAllowed(state, *FindUnit(state, 3), special, 2), "unless the ability ignores challenges");
    test.IsTrue(UseAction(state, 3, 0, {1, {5.0, 5.0, 0.9}}, events), "but can attack the challenger");
    state.world.obstacles.push_back({50, {7.0, 4.0, 1.5}, {0.2, 1.9, 1.5}});
    test.IsTrue(UseAction(state, 3, 0, {2, {5.0, 7.0, 0.9}}, events), "with no view of the challenger, it is free again");
    StartNextTurn(state, events);
    test.IsTrue(IsTargetAllowed(state, *FindUnit(state, 4), shooter.actions[0], 2), "an enemy out of range was never bound");
    StartNextTurn(state, events);
    StartNextTurn(state, events);
    test.IsTrue(FindUnit(state, 3)->challengedBy == kNoCreature, "the challenge ends on the challenger's next turn");
}

// Runs a user's one action against a target right next to or in front of it.
CombatState OneActionFight(const ActionSpec& action, UnitSpec target, const Vec3& targetSpot, CombatEvents& events)
{
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {targetSpot}), {MakeUnit(10, {action})}, {std::move(target)}, PerfectAim(), 1);
    StartNextTurn(state, events);
    return state;
}

void SweepsHitEveryoneInTheArc(TestContext& test)
{
    ActionSpec sweep = MakeAction(ActionKind::Melee, 1.0, 5.0);
    sweep.arcDegrees = 180.0;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}, {5.0, 6.0, 0.0}}, {{6.0, 5.0, 0.0}, {5.0, 4.0, 0.0}, {4.0, 5.0, 0.0}}),
        {MakeUnit(10, {sweep}), MakeUnit(0, {})}, {MakeUnit(1, {}), MakeUnit(1, {}), MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    UseAction(state, 1, 0, {3, {}}, events);
    test.IsNear(FindUnit(state, 3)->health, 25.0, 1e-9, "the target is hit");
    test.IsNear(FindUnit(state, 4)->health, 25.0, 1e-9, "and so is an enemy at the edge of the arc");
    test.IsNear(FindUnit(state, 2)->health, 25.0, 1e-9, "and an ally on the other edge");
    test.IsNear(FindUnit(state, 5)->health, 30.0, 0.0, "but not an enemy behind");
}

void HidingProtectsAndAmbushes(TestContext& test)
{
    ActionSpec hide = MakeAction(ActionKind::Hide, 3.0, 0.0);
    hide.amount = 2.0;
    const ActionSpec shoot = MakeAction(ActionKind::Projectile, 30.0, 6.0);
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{12.0, 5.0, 0.0}}), {MakeUnit(10, {shoot, hide})},
        {MakeUnit(1, {shoot})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    const ActionTarget enemy{2, {12.0, 5.0, 0.9}};
    test.IsTrue(UseAction(state, 1, 1, {1, {}}, events) && FindUnit(state, 1)->hidden, "hiding works away from enemies");
    test.IsTrue(!MoveUnit(state, 1, {6.0, 5.0, 0.0}, events), "and ends movement for the turn");
    StartNextTurn(state, events);
    test.IsTrue(!UseAction(state, 2, 0, {1, {5.0, 5.0, 0.9}}, events), "someone hidden can't be targeted");
    StartNextTurn(state, events);
    UseAction(state, 1, 0, enemy, events);
    test.IsNear(FindUnit(state, 2)->health, 18.0, 1e-9, "the first attack from hiding does double damage");
    test.IsTrue(!FindUnit(state, 1)->hidden, "and gives the attacker away");
    UseAction(state, 1, 0, enemy, events);
    test.IsNear(FindUnit(state, 2)->health, 12.0, 1e-9, "the next one is normal");
    MoveUnit(state, 1, {10.0, 5.0, 0.0}, events);
    test.IsTrue(!UseAction(state, 1, 1, {1, {}}, events), "nobody can hide next to an enemy");
}

void HealingHasLimits(TestContext& test)
{
    ActionSpec heal = MakeAction(ActionKind::Heal, 6.0, 0.0);
    heal.amount = 8.0;
    heal.usesPerFight = 3;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}, {5.0, 7.0, 0.0}, {18.0, 7.0, 0.0}}, {{18.0, 2.0, 0.0}}),
        {MakeUnit(10, {heal}), MakeUnit(1, {}), MakeUnit(1, {})}, {MakeUnit(0, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(!UseAction(state, 1, 0, {2, {}}, events), "a full-health ally can't be healed");
    FindUnit(state, 2)->health = 25.0;
    FindUnit(state, 3)->health = 4.0;
    test.IsTrue(UseAction(state, 1, 0, {2, {}}, events), "a wounded one can");
    test.IsNear(FindUnit(state, 2)->health, 30.0, 1e-9, "up to full health and no further");
    test.IsTrue(!UseAction(state, 1, 0, {3, {}}, events), "not from too far away");
    EndCombat(state, events);
    test.IsNear(FindUnit(state, 3)->health, 20.0, 1e-9, "the two unused heals go to the most wounded after the fight");
}

void LingeringDamageTicksAndCatalyzes(TestContext& test)
{
    ActionSpec dart = MakeAction(ActionKind::Projectile, 30.0, 4.0);
    dart.lingerShare = 1.5; // 6 more over two turns
    dart.lingerTurns = 2;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}}),
        {MakeUnit(10, {dart, MakeAction(ActionKind::Catalyze, 20.0, 0.0)})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    const ActionTarget target{2, {10.0, 5.0, 0.9}};
    test.IsTrue(!UseAction(state, 1, 1, target, events), "nothing to catalyze yet");
    UseAction(state, 1, 0, target, events);
    UseAction(state, 1, 0, target, events);
    UseAction(state, 1, 1, target, events);
    test.IsNear(FindUnit(state, 2)->health, 16.0, 1e-9, "two darts for 4, then both poisons strike at once for 6");
    for (int i = 0; i < 5; ++i)
    {
        StartNextTurn(state, events);
    }
    test.IsNear(FindUnit(state, 2)->health, 4.0, 1e-9, "both poisons strike on two turns and then end");
}

void MindAttacksSkipDefenses(TestContext& test)
{
    ActionSpec dread = MakeAction(ActionKind::Mind, 20.0, 6.0);
    dread.aimPenalty = 2.0;
    dread.moveScale = 0.5;
    UnitSpec guarded = MakeUnit(1, {MakeAction(ActionKind::Projectile, 30.0, 1.0)});
    guarded.armor = 5.0;
    guarded.carriedShieldHealth = 50.0;
    CombatEvents events;
    CombatState state = OneActionFight(dread, guarded, {10.0, 5.0, 0.0}, events);
    FindUnit(state, 2)->shield = 10.0;
    test.IsTrue(UseAction(state, 1, 0, {2, {}}, events), "a target behind a shield still shows its head");
    test.IsNear(FindUnit(state, 2)->health, 24.0, 1e-9, "armor and shields don't stop a mind attack");
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 2)->movementLeft, 3.0, 1e-9, "the target moves half as far");
    test.IsNear(FindUnit(state, 2)->aimPenalty, 2.0, 1e-9, "and aims worse");
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 2)->aimPenalty, 1.0, 1e-9, "until the attacker's next turn");
    state.world.obstacles.push_back({50, {7.5, 5.0, 1.5}, {0.2, 3.0, 1.5}});
    test.IsTrue(!UseAction(state, 1, 0, {2, {}}, events), "a target out of sight is safe");
}

void BlastsRespectCoverAndCooldowns(TestContext& test)
{
    ActionSpec grenade = MakeAction(ActionKind::Blast, 15.0, 7.0);
    grenade.radius = 2.0;
    grenade.cooldown = 3;
    Arena arena = EmptyArena({{4.0, 5.0, 0.0}}, {{10.0, 5.0, 0.0}, {11.0, 6.0, 0.0}, {10.0, 7.0, 0.0}});
    arena.obstacles.push_back({50, {10.0, 6.2, 1.0}, {0.4, 0.1, 1.0}});
    CombatState state = StartCombat(arena, {MakeUnit(10, {grenade})}, {MakeUnit(1, {}), MakeUnit(1, {}), MakeUnit(1, {})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(UseAction(state, 1, 0, {2, {10.0, 5.0, 0.0}}, events), "the first grenade is ready");
    test.IsNear(FindUnit(state, 2)->health, 23.0, 1e-9, "it hits the target");
    test.IsNear(FindUnit(state, 3)->health, 23.0, 1e-9, "and someone close by");
    test.IsNear(FindUnit(state, 4)->health, 30.0, 0.0, "but not someone behind a wall");
    int turns = 0;
    while (!CanUseAction(state, *FindUnit(state, 1), 0) && turns < 10)
    {
        turns += StartNextTurn(state, events) == 1 ? 1 : 0;
    }
    test.IsTrue(turns == 3, "it is ready again three turns later");
}

void SupportAbilitiesWork(TestContext& test)
{
    ActionSpec bless = MakeAction(ActionKind::Empower, 5.0, 0.0);
    bless.amount = 6.0;
    ActionSpec shelter = MakeAction(ActionKind::Sanctuary, 0.0, 0.0);
    shelter.amount = 3.0;
    shelter.radius = 2.0;
    ActionSpec rush = MakeAction(ActionKind::Rush, 0.0, 2.0);
    rush.amount = 4.0;
    ActionSpec burst = MakeAction(ActionKind::Projectile, 30.0, 4.0);
    burst.count = 2;
    ActionSpec suppress = MakeAction(ActionKind::Suppress, 20.0, 0.0);
    suppress.radius = 2.0;
    suppress.aimPenalty = 1.5;
    suppress.drawsFire = true;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}, {5.0, 6.0, 0.0}}, {{12.0, 5.0, 0.0}}),
        {MakeUnit(10, {bless, shelter, suppress}), MakeUnit(9, {rush, burst})}, {MakeUnit(1, {MakeAction(ActionKind::Projectile, 30.0, 5.0)})}, PerfectAim(), 1);
    CombatEvents events;
    StartNextTurn(state, events);
    test.IsTrue(UseAction(state, 1, 0, {2, {}}, events) && UseAction(state, 1, 1, {}, events), "bless an ally and open a sanctuary");
    UseAction(state, 1, 2, {3, {12.0, 5.0, 0.0}}, events);
    test.IsTrue(FindUnit(state, 3)->challengedBy == 1 && FindUnit(state, 3)->aimPenalty == 1.5, "suppressing fire draws its targets and spoils their aim");
    StartNextTurn(state, events);
    UseAction(state, 2, 1, {3, {12.0, 5.0, 0.9}}, events);
    test.IsNear(FindUnit(state, 3)->health, 16.0, 1e-9, "a two-shot burst carries the 6 extra damage once in total");
    UseAction(state, 2, 0, {}, events);
    test.IsNear(FindUnit(state, 2)->movementLeft, 10.0, 1e-9, "a rush adds movement");
    StartNextTurn(state, events);
    UseAction(state, 3, 0, {1, {5.0, 5.0, 0.9}}, events);
    test.IsNear(FindUnit(state, 1)->health, 28.0, 1e-9, "the sanctuary takes 3 off a hit");
}

void ConstructsTakeTurnsButDontCount(TestContext& test)
{
    auto gun = std::make_shared<UnitSpec>(MakeUnit(0, {MakeAction(ActionKind::Projectile, 30.0, 40.0)}));
    gun->id = "gun";
    gun->isConstruct = true;
    gun->canBeHelpedUp = false;
    ActionSpec deploy = MakeAction(ActionKind::Summon, 3.0, 0.0);
    deploy.summons = "gun";
    deploy.summonSpec = gun;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{12.0, 5.0, 0.0}, {12.0, 8.0, 0.0}}), {MakeUnit(10, {deploy})},
        {MakeUnit(1, {MakeAction(ActionKind::Projectile, 30.0, 40.0)}), MakeUnit(0, {})}, PerfectAim(), 1);
    CombatEvents events;
    test.IsTrue(StartNextTurn(state, events) == 1 && FindUnit(state, 4) != nullptr && !FindUnit(state, 4)->standing, "a construct waits off the field");
    test.IsTrue(!UseAction(state, 1, 0, {4, {5.3, 5.0, 0.0}}, events), "it needs room to stand");
    test.IsTrue(UseAction(state, 1, 0, {4, {7.0, 6.0, 0.0}}, events), "and is placed in the open");
    test.IsTrue(StartNextTurn(state, events) == 4, "it acts right after its owner");
    UseAction(state, 4, 0, {3, {12.0, 8.0, 0.9}}, events);
    test.IsTrue(!FindUnit(state, 3)->standing, "and attacks");
    StartNextTurn(state, events);
    UseAction(state, 2, 0, {1, {5.0, 5.0, 0.9}}, events);
    test.IsTrue(WinningTeam(state) == kEnemyTeam, "a construct alone doesn't keep the party in the fight");
}

void HolyBarriersLetTheirOwnSideThrough(TestContext& test)
{
    ActionSpec raise = MakeAction(ActionKind::RaiseWall, 1.0, 0.0);
    raise.radius = 0.9;
    CombatEvents events;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{12.0, 5.0, 0.0}}),
        {MakeUnit(10, {raise, MakeAction(ActionKind::Projectile, 30.0, 10.0)})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    StartNextTurn(state, events);
    UseAction(state, 1, 0, {2, {12.0, 5.0, 0.0}}, events);
    UseAction(state, 1, 1, {2, {12.0, 5.0, 0.9}}, events);
    test.IsNear(FindUnit(state, 2)->health, 20.0, 1e-9, "the party shoots out through its own barrier");
}

void GearNeedsSlotAndProficiency(TestContext& test)
{
    const std::string json = R"({
"items": [
{"id": "club", "slot": "mainHand", "proficiency": "blunt", "action": {"kind": "melee", "cost": 1, "range": 1, "damage": 3}},
{"id": "axe", "slot": "mainHand", "proficiency": "blade", "action": {"kind": "melee", "cost": 1, "range": 1, "damage": 9}},
{"id": "plate", "slot": "armor", "proficiency": "heavy armor", "armor": 3, "moveMeters": -1}],
"classes": [{"id": "fighter", "reaction": {"id": "dodge", "kind": "self", "reduction": 6}, "proficiencies": ["blunt", "blade"], "slots": ["mainHand", "armor"]}],
"units": [{"id": "a", "class": "fighter", "health": 10, "moveMeters": 6, "perception": 10, "initiative": 1, "actionPoints": 2,
"proficiencies": ["heavy armor"], "equipment": ["club", "plate"], "actions": []}],
"testParty": ["a"], "testEnemies": ["a"]})";
    UnitCatalog catalog;
    std::string error;
    test.IsTrue(LoadUnitCatalog(json, "units.json", catalog, error), "classes and gear load: " + error);
    if (catalog.units.empty())
    {
        return;
    }
    UnitSpec unit = catalog.units[0];
    test.IsTrue(unit.armor == 3.0 && unit.moveMeters == 5.0 && unit.reactions.size() == 1 && unit.reactions[0].reduction == 6.0, "gear and class both count");
    test.IsTrue(Equip(unit, *catalog.FindItem("axe")) && unit.actions.size() == 1 && unit.actions[0].damage == 9.0, "a new weapon replaces the old one's attack");
    unit.proficiencies = {"blunt"};
    test.IsTrue(!Equip(unit, *catalog.FindItem("plate")), "no proficiency, no plate");

    std::string unproficient = json;
    unproficient.replace(unproficient.find("[\"heavy armor\"]"), 15, "[]");
    test.IsTrue(!LoadUnitCatalog(unproficient, "units.json", catalog, error) &&
            error.find("can't equip \"plate\": it needs a free armor slot and proficiency with heavy armor") != std::string::npos,
        "the loader explains what is missing, got: " + error);
}

void LeavingReachIsPunished(TestContext& test)
{
    UnitSpec guard = MakeUnit(1, {MakeAction(ActionKind::Melee, 1.0, 8.0)});
    guard.reactions = {{"opportunity", ReactionKind::Opportunity, 0.0, 0.0}};
    const auto start = [&](double health, CombatEvents& events)
    {
        CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{6.0, 5.0, 0.0}}), {MakeUnit(10, {})}, {guard}, PerfectAim(), 1);
        StartNextTurn(state, events);
        FindUnit(state, 1)->health = health;
        return state;
    };
    CombatEvents events;
    CombatState state = start(30.0, events);
    MoveUnit(state, 1, {5.3, 5.8, 0.0}, events);
    test.IsNear(FindUnit(state, 1)->health, 30.0, 0.0, "circling within reach is safe");
    events.clear();
    MoveUnit(state, 1, {2.0, 5.0, 0.0}, events);
    test.IsNear(FindUnit(state, 1)->health, 22.0, 1e-9, "walking away costs a hit");
    test.IsNear(FindUnit(state, 1)->body.feet.x, 2.0, 0.2, "but the walk goes on");
    test.IsTrue(CountEvents(events, CombatEventType::Moved) == 2, "in two legs, for playback");
    MoveUnit(state, 1, {4.9, 5.0, 0.0}, events);
    MoveUnit(state, 1, {4.0, 5.0, 0.0}, events);
    test.IsNear(FindUnit(state, 1)->health, 22.0, 1e-9, "only once per round");

    CombatState deadly = start(5.0, events);
    MoveUnit(deadly, 1, {2.0, 5.0, 0.0}, events);
    test.IsTrue(!FindUnit(deadly, 1)->standing && FindUnit(deadly, 1)->body.feet.x > 3.0, "someone struck down falls where they were hit");
}

void BlockNeedsAShield(TestContext& test)
{
    UnitSpec bearer = MakeUnit(1, {});
    bearer.carriedShieldHealth = 20.0;
    bearer.reactions = {{"block", ReactionKind::Block, 6.0, 0.0}};
    CombatEvents events;
    CombatState state = OneActionFight(MakeAction(ActionKind::Projectile, 30.0, 10.0), bearer, {10.0, 5.0, 0.0}, events);
    FindUnit(state, 2)->facingDegrees = 0.0;
    std::erase_if(state.world.obstacles, [](const Obstacle& obstacle) { return obstacle.ownerId == 2; });
    const ActionTarget target{2, {10.0, 5.0, 0.9}};
    UseAction(state, 1, 0, target, events);
    test.IsNear(FindUnit(state, 2)->health, 26.0, 1e-9, "a shield blocks a hit that gets around it");
    FindUnit(state, 2)->reactionReady = true;
    FindUnit(state, 2)->carriedShieldHealth = 0.0;
    UseAction(state, 1, 0, target, events);
    test.IsNear(FindUnit(state, 2)->health, 16.0, 1e-9, "a broken shield blocks nothing");
}

void WeaponMasteriesWork(TestContext& test)
{
    // Blunt: 6 damage against 8 absorbed. Four points use up all 8, and the other 2 get through.
    ActionSpec maul = MakeAction(ActionKind::Melee, 1.0, 6.0);
    maul.absorbedShare = 0.5;
    CombatEvents events;
    CombatState shielded = OneActionFight(maul, MakeUnit(1, {}), {6.0, 5.0, 0.0}, events);
    FindUnit(shielded, 2)->shield = 8.0;
    UseAction(shielded, 1, 0, {2, {}}, events);
    test.IsNear(FindUnit(shielded, 2)->health, 28.0, 1e-9, "blunt mastery needs half as much damage to get through a shield");
    test.IsNear(FindUnit(shielded, 2)->shield, 0.0, 1e-9, "and uses the shield up");
    UnitSpec plated = MakeUnit(1, {});
    plated.armor = 4.0;
    CombatState armored = OneActionFight(maul, plated, {6.0, 5.0, 0.0}, events);
    UseAction(armored, 1, 0, {2, {}}, events);
    test.IsNear(FindUnit(armored, 2)->health, 26.0, 1e-9, "armor counts half against it");

    ActionSpec dagger = MakeAction(ActionKind::Melee, 1.0, 4.0);
    dagger.streakShare = 0.25;
    CombatState streak = OneActionFight(dagger, MakeUnit(1, {}), {6.0, 5.0, 0.0}, events);
    for (int i = 0; i < 3; ++i)
    {
        UseAction(streak, 1, 0, {2, {}}, events);
    }
    test.IsNear(FindUnit(streak, 2)->health, 15.0, 1e-9, "three daggers in a row hit for 4, 5 and 6");
}

void OffHandStrikesFollowAttacks(TestContext& test)
{
    ActionSpec offHand = MakeAction(ActionKind::Melee, 1.0, 3.0);
    offHand.cost = 0;
    offHand.oncePerTurn = true;
    offHand.followsAttack = true;
    CombatEvents events;
    CombatState state = StartCombat(EmptyArena({{5.0, 5.0, 0.0}}, {{6.0, 5.0, 0.0}}),
        {MakeUnit(10, {MakeAction(ActionKind::Melee, 1.0, 5.0), offHand})}, {MakeUnit(1, {})}, PerfectAim(), 1);
    StartNextTurn(state, events);
    test.IsTrue(!UseAction(state, 1, 1, {2, {}}, events), "the off hand doesn't strike first");
    UseAction(state, 1, 0, {2, {}}, events);
    test.IsTrue(UseAction(state, 1, 1, {2, {}}, events), "but follows an attack");
    test.IsTrue(!UseAction(state, 1, 1, {2, {}}, events) && FindUnit(state, 1)->actionPoints == 2, "once per turn, for free");
    test.IsNear(FindUnit(state, 2)->health, 22.0, 1e-9, "both hits land");
}

void HandsFillUp(TestContext& test)
{
    ItemSpec mace;
    mace.id = "mace";
    mace.slot = "mainHand";
    mace.proficiency = "any";
    ItemSpec greatsword = mace;
    greatsword.id = "greatsword";
    greatsword.twoHanded = true;
    ItemSpec symbol = mace;
    symbol.id = "symbol";
    symbol.slot = "symbol";
    symbol.alternateSlot = "offHand";
    ItemSpec shield = mace;
    shield.id = "shield";
    shield.slot = "offHand";
    shield.carriedShieldHealth = 20.0;

    UnitSpec healer;
    healer.proficiencies = {"any"};
    healer.slots = {"mainHand", "offHand"};
    test.IsTrue(Equip(healer, mace) && Equip(healer, symbol) && healer.equipment.size() == 2, "a mace leaves the off hand free for a symbol");
    test.IsTrue(Equip(healer, greatsword) && healer.equipment.size() == 1, "a greatsword takes both hands");
    test.IsTrue(Equip(healer, symbol) && healer.equipment.size() == 1 && healer.equipment[0].id == "symbol", "and has to go before the symbol comes back");

    UnitSpec knight = healer;
    knight.equipment.clear();
    knight.slots.push_back("symbol");
    test.IsTrue(Equip(knight, greatsword) && Equip(knight, symbol) && knight.equipment.size() == 2, "a symbol slot leaves both hands free");
    test.IsTrue(Equip(knight, shield) && knight.equipment.size() == 2 && knight.carriedShieldHealth == 20.0, "a shield replaces the greatsword, not the symbol");
}

void DelvesWearPartiesDown(TestContext& test)
{
    DelveSettings settings;
    settings.enemyGroups = {{MakeUnit(5, {MakeAction(ActionKind::Projectile, 30.0, 6.0)})}};
    settings.growthPerFight = 0.2;
    const std::vector<UnitSpec> party{MakeUnit(12, {MakeAction(ActionKind::Projectile, 30.0, 8.0)}), MakeUnit(8, {MakeAction(ActionKind::Projectile, 30.0, 8.0)})};
    const AimTuning aim{4.0, 10.0, 0.07, 0.25, 12.0};
    int restored = 0;
    int unrestored = 0;
    for (std::uint64_t seed = 1; seed <= 6; ++seed)
    {
        settings.restoreEvery = 2;
        const DelveReport often = RunAutoDelve(party, settings, aim, seed);
        test.IsTrue(often.fightsWon == RunAutoDelve(party, settings, aim, seed).fightsWon, "the same seed plays the same delve");
        settings.restoreEvery = 0;
        restored += often.fightsWon;
        unrestored += RunAutoDelve(party, settings, aim, seed).fightsWon;
    }
    test.IsTrue(restored > unrestored, "restoration gets a party deeper");
}

void AutomatedFightsAreSound(TestContext& test)
{
    ActionSpec blow = MakeAction(ActionKind::Melee, 0.8, 8.0);
    blow.push = 1.0;
    const UnitSpec fighter = MakeUnit(8, {blow});
    const UnitSpec shooter = MakeUnit(12, {MakeAction(ActionKind::Projectile, 30.0, 8.0)});
    const AimTuning aim{4.0, 10.0, 0.07, 0.25, 12.0};
    int finished = 0;
    for (std::uint64_t seed = 1; seed <= 12; ++seed)
    {
        const Arena arena = BuildRandomArena(seed);
        CombatEvents first;
        CombatEvents second;
        const FightReport report = RunAutoFight(arena, {fighter, shooter, shooter}, {fighter, fighter, shooter}, aim, seed, &first);
        RunAutoFight(arena, {fighter, shooter, shooter}, {fighter, fighter, shooter}, aim, seed, &second);
        finished += report.winner != kNoTeam ? 1 : 0;

        const bool same = first.size() == second.size() && std::equal(first.begin(), first.end(), second.begin(),
            [](const CombatEvent& a, const CombatEvent& b)
            { return a.type == b.type && a.targetId == b.targetId && a.amount == b.amount && Length(a.to - b.to) == 0.0; });
        test.IsTrue(same, "the same seed plays the same fight");

        for (const CombatEvent& e : first)
        {
            if (e.type != CombatEventType::Moved && e.type != CombatEventType::Pushed)
            {
                continue;
            }
            test.IsTrue(e.type == CombatEventType::Pushed || e.amount <= 6.0 + 1e-9, "no move is longer than the unit's movement");
            Creature body;
            body.id = 1;
            body.feet = e.to;
            CollisionWorld room;
            room.obstacles = arena.obstacles;
            const auto overlap = SweepSphere(room, body.feet + Vec3{0.0, 0.0, 0.8}, {0.0, 0.0, 1.0}, 0.0, 0.2);
            test.IsTrue(!overlap, "nobody ends up inside a wall");
        }
    }
    test.IsTrue(finished == 12, "every fight ends before the round limit");
}

void UnitDataIsChecked(TestContext& test)
{
    const std::string good = "{\n\"units\": [\n{\"id\": \"a\", \"health\": 10, \"moveMeters\": 6, \"perception\": 10, \"initiative\": 1,\n"
                             "\"actionPoints\": 2, \"actions\": [\n{\"id\": \"hit\", \"kind\": \"melee\", \"cost\": 1, \"range\": 1, \"damage\": 3}\n]}],\n"
                             "\"testParty\": [\"a\"],\n\"testEnemies\": [\"a\"]\n}";
    UnitCatalog catalog;
    std::string error;
    test.IsTrue(LoadUnitCatalog(good, "units.json", catalog, error), "valid units load: " + error);
    test.IsTrue(catalog.Find("a") != nullptr && catalog.Find("a")->actions.size() == 1, "the unit has its action");

    const auto fails = [&](const std::string& from, const std::string& to, const std::string& expected)
    {
        std::string json = good;
        json.replace(json.find(from), from.size(), to);
        std::string message;
        test.IsTrue(!LoadUnitCatalog(json, "units.json", catalog, message) && message == expected,
            "expected \"" + expected + "\", got \"" + message + "\"");
    };
    fails("\"melee\"", "\"meelee\"", "units.json:5: unknown kind \"meelee\"");
    fails(", \"damage\": 3", "", "units.json:5: missing field \"damage\"");
    fails("\"cost\": 1,", "\"cost\": 1, \"cots\": 2,", "units.json:5: unknown field \"cots\"");
    fails("\"cost\": 1,", "\"cost\": 1.5,", "units.json:5: \"cost\" must be a whole number");
    fails("\"testParty\": [\"a\"]", "\"testParty\": [\"b\"]", "units.json:7: unknown unit \"b\"");
}
}

void AddCombatTests(std::vector<SelfTestEntry>& entries)
{
    entries.push_back({"Walking goes around walls", WalkingGoesAroundWalls});
    entries.push_back({"Movement is spent and refilled", MovementIsSpent});
    entries.push_back({"Action points limit actions", ActionPointsLimitActions});
    entries.push_back({"Shields and reactions reduce damage", ShieldsAndReactionsReduceDamage});
    entries.push_back({"Melee pushes, and walls stop pushes", MeleePushesIntoWalls});
    entries.push_back({"Raised walls block shots and expire", RaisedWallsBlockAndExpire});
    entries.push_back({"Hazards burn on turn start and crossing", HazardsBurnOnTurnStartAndCrossing});
    entries.push_back({"Downed units can be helped up", DownedUnitsCanBeHelpedUp});
    entries.push_back({"Marks help only one team", MarksHelpOnlyOneTeam});
    entries.push_back({"Carried shields cover the front", CarriedShieldsCoverTheFront});
    entries.push_back({"Shields never block their owner", ShieldsNeverBlockTheirOwner});
    entries.push_back({"Armor favors heavy hits", ArmorFavorsHeavyHits});
    entries.push_back({"Challenges force attacks", ChallengesForceAttacks});
    entries.push_back({"Sweeps hit everyone in the arc", SweepsHitEveryoneInTheArc});
    entries.push_back({"Hiding protects and ambushes", HidingProtectsAndAmbushes});
    entries.push_back({"Healing has limits", HealingHasLimits});
    entries.push_back({"Lingering damage ticks and catalyzes", LingeringDamageTicksAndCatalyzes});
    entries.push_back({"Mind attacks skip defenses", MindAttacksSkipDefenses});
    entries.push_back({"Blasts respect cover and cooldowns", BlastsRespectCoverAndCooldowns});
    entries.push_back({"Support abilities work", SupportAbilitiesWork});
    entries.push_back({"Constructs take turns but don't count", ConstructsTakeTurnsButDontCount});
    entries.push_back({"Holy barriers let their own side through", HolyBarriersLetTheirOwnSideThrough});
    entries.push_back({"Gear needs a slot and a proficiency", GearNeedsSlotAndProficiency});
    entries.push_back({"Leaving reach is punished", LeavingReachIsPunished});
    entries.push_back({"Block needs a shield", BlockNeedsAShield});
    entries.push_back({"Weapon masteries work", WeaponMasteriesWork});
    entries.push_back({"Off-hand strikes follow attacks", OffHandStrikesFollowAttacks});
    entries.push_back({"Hands fill up", HandsFillUp});
    entries.push_back({"Delves wear parties down", DelvesWearPartiesDown});
    entries.push_back({"Automated fights are sound", AutomatedFightsAreSound});
    entries.push_back({"Unit data is checked", UnitDataIsChecked});
}
}
