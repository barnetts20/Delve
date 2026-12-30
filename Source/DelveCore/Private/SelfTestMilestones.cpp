#include "SelfTestContext.h"

#include "DelveCore/Combat.h"
#include "DelveCore/Milestones.h"

#include <memory>
#include <utility>

namespace delve
{
namespace
{
const Vec3 kNear{6.0, 5.0, 0.0};
const Vec3 kFar{12.0, 5.0, 0.0};

ActionSpec MakeAction(ActionKind kind, double range, double damage)
{
    ActionSpec action;
    action.id = "test";
    action.kind = kind;
    action.range = range;
    action.damage = damage;
    return action;
}

ActionSpec Blow(double damage) { return MakeAction(ActionKind::Melee, 1.0, damage); }
ActionSpec Shot(double damage) { return MakeAction(ActionKind::Projectile, 30.0, damage); }

UnitSpec MakeUnit(double initiative, std::vector<ActionSpec> actions, std::vector<PassiveSpec> passives = {})
{
    UnitSpec unit;
    unit.id = "test";
    unit.health = 30.0;
    unit.initiative = initiative;
    unit.actions = std::move(actions);
    unit.passives = std::move(passives);
    return unit;
}

// Up to two party members stand beside each other in an empty 20 by 10 m room.
CombatState Start(const std::vector<UnitSpec>& party, const std::vector<UnitSpec>& enemies, std::vector<Vec3> enemySpots, CombatEvents& events)
{
    Arena arena;
    arena.bounds = {0.0, 0.0, 20.0, 10.0};
    arena.obstacles.push_back({100, {10.0, 5.0, -0.1}, {10.0, 5.0, 0.1}});
    arena.partySpots = {{5.0, 5.0, 0.0}, {4.0, 7.0, 0.0}};
    arena.enemySpots = std::move(enemySpots);
    CombatState state = StartCombat(arena, party, enemies, {0.0, 10.0, 0.0, 0.0, 0.0}, 1);
    StartNextTurn(state, events);
    return state;
}

ActionTarget At(const CombatState& state, int id)
{
    return {id, FindUnit(state, id)->body.feet + Vec3{0.0, 0.0, 0.9}};
}

double Health(const CombatState& state, int id) { return FindUnit(state, id)->health; }

void KillsCanReward(TestContext& test)
{
    CombatEvents events;
    ActionSpec blow = Blow(20.0);
    blow.tag = "mainHand";
    CombatState state = Start({MakeUnit(10, {blow}, {{PassiveKind::KillStack, 0.1}, {PassiveKind::KillPoint, 1.0},
                                  {PassiveKind::KillEmpower, 0.5}, {PassiveKind::KillHeal, 0.1}, {PassiveKind::KillChain, 0.5}})},
        {MakeUnit(1, {}), MakeUnit(1, {}), MakeUnit(1, {})}, {kNear, {5.0, 6.0, 0.0}, {18.0, 9.0, 0.0}}, events);
    FindUnit(state, 1)->health = 10.0;
    FindUnit(state, 2)->health = 20.0;
    UseAction(state, 1, 0, At(state, 2), events);
    const Unit& killer = *FindUnit(state, 1);
    test.IsTrue(killer.actionPoints == 3, "a kill gives the action point back");
    test.IsNear(killer.health, 13.0, 1e-9, "and heals a tenth of maximum health");
    test.IsNear(Health(state, 3), 15.0, 1e-9, "and hurts the enemy next to the victim for half the victim's health");
    test.IsNear(HitDamage(killer, blow), 32.0, 1e-9, "and adds a tenth more damage, and half an attack to the next one");
}

void HurtUnitsCanFightBack(TestContext& test)
{
    CombatEvents events;
    CombatState state = Start({MakeUnit(10, {Blow(25.0)})}, {MakeUnit(1, {Blow(4.0)}, {{PassiveKind::SecondWind, 0.5}, {PassiveKind::SurviveOnce, 0.1},
                                  {PassiveKind::Riposte, 1.0}, {PassiveKind::Pain, 0.05}})}, {kNear}, events);
    UseAction(state, 1, 0, At(state, 2), events);
    test.IsNear(Health(state, 2), 20.0, 1e-9, "a second wind restores half");
    test.IsNear(Health(state, 1), 30.0 - 4.0 * (1.0 + 0.05 * 10.0 / 3.0), 1e-9, "the target strikes back, harder for being hurt");
    UseAction(state, 1, 0, At(state, 2), events);
    test.IsNear(Health(state, 2), 3.0, 1e-9, "survives one killing blow");
    test.IsTrue(Health(state, 1) > 25.0, "strikes back only once per round");
    UseAction(state, 1, 0, At(state, 2), events);
    test.IsTrue(!FindUnit(state, 2)->standing, "but not a second one");
}

void MovementCanBePunished(TestContext& test)
{
    CombatEvents events;
    UnitSpec guard = MakeUnit(1, {Blow(5.0)}, {{PassiveKind::StopMovement, 1.0}});
    guard.reactions = {{"opportunity", ReactionKind::Opportunity, 0.0, 0.0}};
    CombatState held = Start({MakeUnit(10, {})}, {guard}, {kNear}, events);
    MoveUnit(held, 1, {2.0, 5.0, 0.0}, events);
    test.IsTrue(FindUnit(held, 1)->body.feet.x > 4.0 && FindUnit(held, 1)->movementLeft == 0.0, "a sentinel stops whoever tries to leave");

    CombatState watched = Start({MakeUnit(10, {})}, {MakeUnit(1, {Shot(5.0)}, {{PassiveKind::Overwatch, 1.0}, {PassiveKind::ExtraReaction, 1.0}})}, {kFar}, events);
    for (const double x : {6.0, 7.0, 8.0})
    {
        MoveUnit(watched, 1, {x, 5.0, 0.0}, events);
    }
    test.IsNear(Health(watched, 1), 20.0, 1e-9, "overwatch shoots at movement, twice with an extra reaction");
}

void GuardsProtect(TestContext& test)
{
    CombatEvents events;
    ActionSpec challenge = MakeAction(ActionKind::Challenge, 0.0, 0.0);
    challenge.radius = 12.0;
    CombatState state = Start({MakeUnit(10, {challenge}, {{PassiveKind::WeakenChallenged, 0.5}, {PassiveKind::LongChallenge, 1.0}, {PassiveKind::Interpose, 1.0}}), MakeUnit(1, {})},
        {MakeUnit(5, {Shot(10.0)})}, {{5.0, 8.0, 0.0}}, events);
    ActionSpec special = Shot(10.0);
    special.ignoresChallenge = true;
    FindUnit(state, 3)->spec.actions[0] = special;
    StartNextTurn(state, events);
    UseAction(state, 3, 0, At(state, 2), events);
    test.IsTrue(Health(state, 1) == 20.0 && Health(state, 2) == 30.0, "a guard takes the first hit for an ally");
    UseAction(state, 3, 0, At(state, 2), events);
    test.IsNear(Health(state, 2), 20.0, 1e-9, "but only one per round");
    StartNextTurn(state, events);
    StartNextTurn(state, events);
    UseAction(state, 1, 0, {1, {}}, events);
    StartNextTurn(state, events);
    UseAction(state, 3, 0, At(state, 1), events);
    test.IsNear(Health(state, 1), 15.0, 1e-9, "a challenged enemy does half the damage");
    StartNextTurn(state, events);
    StartNextTurn(state, events);
    test.IsTrue(FindUnit(state, 3)->challengedBy == 1, "and a long challenge is still there a round later");
}

void ShieldsCanDoMore(TestContext& test)
{
    CombatEvents events;
    UnitSpec warded = MakeUnit(1, {}, {{PassiveKind::StartShield, 0.2}, {PassiveKind::ShieldRegen, 0.1}, {PassiveKind::Reflect, 1.0}});
    warded.reactions = {{"ward", ReactionKind::Self, 4.0, 0.0}};
    CombatState state = Start({MakeUnit(10, {Shot(9.0)})}, {warded}, {kFar}, events);
    test.IsNear(FindUnit(state, 2)->shield, 6.0, 1e-9, "a barrier is there from the start");
    UseAction(state, 1, 0, At(state, 2), events);
    test.IsNear(FindUnit(state, 2)->shield, 1.0, 1e-9, "the ward and then the barrier absorb the hit");
    test.IsNear(Health(state, 1), 26.0, 1e-9, "and the ward sends its part back");
    StartNextTurn(state, events);
    test.IsNear(FindUnit(state, 2)->shield, 4.0, 1e-9, "the barrier recovers");

    UnitSpec bearer = MakeUnit(1, {}, {{PassiveKind::ShieldReturns, 0.5}});
    bearer.carriedShieldHealth = 10.0;
    CombatState carried = Start({MakeUnit(10, {Shot(12.0)})}, {bearer}, {kFar}, events);
    UseAction(carried, 1, 0, {2, {12.0, 5.0, 1.0}}, events);
    test.IsNear(FindUnit(carried, 2)->carriedShieldHealth, 5.0, 1e-9, "a broken shield comes back at half");
    UseAction(carried, 1, 0, {2, {12.0, 5.0, 1.0}}, events);
    test.IsNear(FindUnit(carried, 2)->carriedShieldHealth, 0.0, 1e-9, "once");
}

void LingeringDamageCanSpread(TestContext& test)
{
    CombatEvents events;
    ActionSpec dart = Shot(10.0);
    dart.lingerShare = 1.0;
    dart.lingerTurns = 2;
    CombatState state = Start({MakeUnit(10, {dart, Shot(10.0)}, {{PassiveKind::LingerSpread, 1.0}, {PassiveKind::LingerVulnerable, 0.5}})},
        {MakeUnit(1, {}), MakeUnit(1, {})}, {kFar, {12.0, 7.0, 0.0}}, events);
    UseAction(state, 1, 0, At(state, 2), events);
    UseAction(state, 1, 1, At(state, 2), events);
    test.IsNear(Health(state, 2), 5.0, 1e-9, "a poisoned target takes half again as much");
    UseAction(state, 1, 1, At(state, 2), events);
    test.IsTrue(FindUnit(state, 3)->lingering.size() == 1, "and its poison moves on when it dies");
}

void SpecialShotsAndBlows(TestContext& test)
{
    CombatEvents events;
    ActionSpec lance = Shot(10.0);
    lance.pierces = 1;
    CombatState line = Start({MakeUnit(10, {lance})}, {MakeUnit(1, {}), MakeUnit(1, {}), MakeUnit(1, {})}, {{9.0, 5.0, 0.0}, kFar, {15.0, 5.0, 0.0}}, events);
    UseAction(line, 1, 0, At(line, 2), events);
    test.IsTrue(Health(line, 2) == 20.0 && Health(line, 3) == 20.0 && Health(line, 4) == 30.0, "a piercing shot hits two in a line, not three");

    UnitSpec two = MakeUnit(1, {});
    ActionSpec bash = Blow(3.0);
    bash.dazes = 1;
    CombatState dazed = Start({MakeUnit(10, {bash})}, {two}, {kNear}, events);
    UseAction(dazed, 1, 0, At(dazed, 2), events);
    StartNextTurn(dazed, events);
    test.IsTrue(FindUnit(dazed, 2)->actionPoints == 2, "a dazed target has one action point fewer");
    StartNextTurn(dazed, events);
    UseAction(dazed, 1, 0, At(dazed, 2), events);
    StartNextTurn(dazed, events);
    test.IsTrue(FindUnit(dazed, 2)->actionPoints == 3, "but not two turns running");

    ActionSpec concuss = Blow(1.0);
    concuss.weakenShare = 0.2;
    CombatState weak = Start({MakeUnit(10, {concuss})}, {MakeUnit(1, {Blow(10.0)})}, {kNear}, events);
    for (int i = 0; i < 3; ++i)
    {
        UseAction(weak, 1, 0, At(weak, 2), events);
    }
    StartNextTurn(weak, events);
    UseAction(weak, 2, 0, At(weak, 1), events);
    test.IsNear(Health(weak, 1), 24.5, 1e-9, "three concussions take off 45%, the most allowed");
    StartNextTurn(weak, events);
    test.IsNear(FindUnit(weak, 2)->weakened, 0.0, 0.0, "until the attacker's next turn");

    ActionSpec shove = MakeAction(ActionKind::Shove, 10.0, 0.0);
    shove.push = 5.0;
    CombatState pushed = Start({MakeUnit(10, {shove}, {{PassiveKind::Domino, 1.0}})}, {MakeUnit(1, {}), MakeUnit(1, {})}, {{8.0, 5.0, 0.0}, {10.0, 5.0, 0.0}}, events);
    UseAction(pushed, 1, 0, At(pushed, 2), events);
    test.IsTrue(Health(pushed, 2) == 22.0 && Health(pushed, 3) == 22.0, "an enemy pushed into another hurts both, twice as hard");

    ActionSpec hide = MakeAction(ActionKind::Hide, 1.0, 0.0);
    hide.amount = 1.0;
    CombatState ambush = Start({MakeUnit(10, {hide, Shot(5.0)}, {{PassiveKind::Execute, 0.5}, {PassiveKind::StayHidden, 1.0}})}, {MakeUnit(1, {}), MakeUnit(1, {})},
        {kFar, {12.0, 8.0, 0.0}}, events);
    FindUnit(ambush, 2)->health = 15.0;
    UseAction(ambush, 1, 0, {1, {}}, events);
    UseAction(ambush, 1, 1, At(ambush, 2), events);
    test.IsTrue(!FindUnit(ambush, 2)->standing && FindUnit(ambush, 1)->hidden, "an execution from hiding kills and stays hidden");
    UseAction(ambush, 1, 1, At(ambush, 3), events);
    test.IsTrue(Health(ambush, 3) == 25.0 && !FindUnit(ambush, 1)->hidden, "a healthy target survives, and the attacker is seen");
}

ActionSpec Typed(ActionSpec action, DamageType type)
{
    action.damageType = type;
    return action;
}

std::size_t Index(DamageType type) { return static_cast<std::size_t>(type); }

void DamageTypesDiffer(TestContext& test)
{
    // Health lost to one 10-damage shot by a target with 4 armor and 10 points of energy shield, or only one of the two.
    const auto lossFrom = [](DamageType type, double armor, double shield, double resist)
    {
        CombatEvents events;
        UnitSpec target = MakeUnit(1, {});
        target.armor = armor;
        target.energyShield = shield;
        target.resist[Index(type)] = resist;
        CombatState state = Start({MakeUnit(10, {Typed(Shot(10.0), type)})}, {target}, {kFar}, events);
        UseAction(state, 1, 0, At(state, 2), events);
        return 30.0 - Health(state, 2);
    };
    test.IsNear(lossFrom(DamageType::Blunt, 4.0, 0.0, 0.0), 6.0, 1e-9, "armor stops blunt damage in full");
    test.IsNear(lossFrom(DamageType::Pierce, 4.0, 0.0, 0.0), 8.0, 1e-9, "and piercing damage by half");
    test.IsNear(lossFrom(DamageType::Heat, 4.0, 0.0, 0.0), 8.0, 1e-9, "and heat by half");
    test.IsNear(lossFrom(DamageType::Electric, 4.0, 0.0, 0.0), 10.0, 1e-9, "but not electric");
    test.IsNear(lossFrom(DamageType::Blunt, 0.0, 10.0, 0.0), 0.0, 1e-9, "an energy shield absorbs a hit");
    test.IsNear(lossFrom(DamageType::Electric, 0.0, 10.0, 0.0), 5.0, 1e-9, "electric needs only half as much to break it");
    test.IsNear(lossFrom(DamageType::Cold, 0.0, 0.0, 0.5), 5.0, 1e-9, "resistance stops a share");
    test.IsNear(lossFrom(DamageType::Holy, 0.0, 0.0, -0.5), 15.0, 1e-9, "a weakness adds one");
}

void DamageTypesLeaveMarks(TestContext& test)
{
    const auto shoot = [](DamageType type, UnitSpec target, int shots, CombatEvents& events)
    {
        CombatState state = Start({MakeUnit(10, {Typed(Shot(2.0), type)}), MakeUnit(0, {})}, {std::move(target), MakeUnit(0, {})}, {kFar, {12.0, 7.0, 0.0}}, events);
        FindUnit(state, 1)->actionPoints = shots;
        for (int i = 0; i < shots; ++i)
        {
            UseAction(state, 1, 0, At(state, 3), events);
        }
        return state;
    };
    CombatEvents events;
    UnitSpec machine = MakeUnit(5, {});
    machine.isLiving = false;
    test.IsTrue(FindUnit(shoot(DamageType::Heat, MakeUnit(5, {}), 1, events), 3)->lingering.size() == 1, "heat burns");
    test.IsTrue(FindUnit(shoot(DamageType::Slash, MakeUnit(5, {}), 1, events), 3)->lingering.size() == 1, "slashing makes the living bleed");
    test.IsTrue(FindUnit(shoot(DamageType::Slash, machine, 1, events), 3)->lingering.empty(), "but not machines");
    test.IsNear(Health(shoot(DamageType::Electric, MakeUnit(5, {}), 1, events), 4), 29.5, 1e-9, "electric jumps to whoever is close, at a quarter");
    test.IsNear(FindUnit(shoot(DamageType::Holy, MakeUnit(5, {}), 1, events), 2)->shield, 0.4, 1e-9, "holy damage shields an ally");

    CombatState chilled = shoot(DamageType::Cold, MakeUnit(5, {}), 4, events);
    StartNextTurn(chilled, events);
    test.IsNear(FindUnit(chilled, 3)->movementLeft, 6.0 * 0.4, 1e-9, "four cold hits take away 60% of movement");
    test.IsTrue(FindUnit(chilled, 3)->actionPoints == 2, "and freeze, for an action point");

    UnitSpec plated = MakeUnit(5, {});
    plated.armor = 1.0;
    test.IsNear(FindUnit(shoot(DamageType::Caustic, plated, 3, events), 3)->armorLost, 1.0, 1e-9, "caustic damage eats armor until it is gone");

    ActionSpec heal = MakeAction(ActionKind::Heal, 10.0, 0.0);
    heal.amount = 10.0;
    CombatState poisoned = Start({MakeUnit(10, {heal})}, {MakeUnit(1, {})}, {kFar}, events);
    FindUnit(poisoned, 1)->health = 10.0;
    FindUnit(poisoned, 1)->lingering.push_back({2, 1.0, 2, DamageType::Poison});
    UseAction(poisoned, 1, 0, At(poisoned, 1), events);
    test.IsNear(Health(poisoned, 1), 15.0, 1e-9, "poison halves healing");
}

void AssistsCountAsKills(TestContext& test)
{
    CombatEvents events;
    const std::vector<PassiveSpec> rewards{{PassiveKind::KillPoint, 1.0}, {PassiveKind::KillHeal, 0.1}};
    CombatState state = Start({MakeUnit(10, {Shot(10.0)}, rewards), MakeUnit(9, {Shot(25.0)}, rewards)}, {MakeUnit(1, {}), MakeUnit(0, {})}, {kFar, {12.0, 8.0, 0.0}}, events);
    FindUnit(state, 1)->health = 10.0;
    FindUnit(state, 2)->health = 10.0;
    UseAction(state, 1, 0, At(state, 3), events);
    StartNextTurn(state, events);
    UseAction(state, 2, 0, At(state, 3), events);
    test.IsTrue(Health(state, 1) == 13.0 && Health(state, 2) == 13.0, "everyone who hurt the victim this round is rewarded");
    test.IsTrue(FindUnit(state, 2)->actionPoints == 3, "the killer gets the action point now");
    StartNextTurn(state, events);
    StartNextTurn(state, events);
    test.IsTrue(FindUnit(state, 1)->actionPoints == 4, "and the helper on their next turn");
}

void AnalyzingHelpsTheNextAttack(TestContext& test)
{
    CombatEvents events;
    ActionSpec analyze = MakeAction(ActionKind::Analyze, 25.0, 0.0);
    analyze.amount = 0.5;
    ActionSpec burst = Shot(2.0);
    burst.count = 2;
    CombatState state = Start({MakeUnit(10, {analyze}), MakeUnit(9, {burst})}, {MakeUnit(1, {})}, {kFar}, events);
    test.IsTrue(UseAction(state, 1, 0, At(state, 3), events), "an enemy in view can be analyzed");
    StartNextTurn(state, events);
    UseAction(state, 2, 0, At(state, 3), events);
    test.IsNear(Health(state, 3), 24.0, 1e-9, "every shot of the next attack does half again as much");
    UseAction(state, 2, 0, At(state, 3), events);
    test.IsNear(Health(state, 3), 20.0, 1e-9, "and the attack after that is normal");
}

void MilestonesChangeUnits(TestContext& test)
{
    UnitCatalog catalog;
    catalog.classes.push_back({"fighter", {}, {}, {}, {}});
    const std::string json = R"({"milestones": [
{"id": "spec", "name": "Specialization", "pool": "fighter", "level": 5, "description": "x", "effects": [{"kind": "action", "target": "mainHand", "field": "damage", "scale": 1.5}]},
{"id": "mastery", "name": "Mastery", "pool": "fighter", "level": 10, "needs": "spec", "description": "x", "effects": [
{"kind": "action", "target": "mainHand", "field": "range", "add": 1, "whenHolding": "blade"}, {"kind": "action", "target": "mainHand", "field": "push", "add": 2, "whenHolding": "blunt"}]},
{"id": "tough", "name": "Tough", "pool": "fighter", "level": 5, "description": "x", "effects": [{"kind": "stat", "field": "health", "scale": 2}, {"kind": "passive", "passive": "killPoint", "value": 1}]},
{"id": "quick", "name": "Quick", "pool": "fighter", "level": 5, "description": "x", "effects": [{"kind": "copy", "target": "mainHand", "id": "quickHit", "cost": 0}]},
{"id": "block", "name": "Block", "pool": "fighter", "level": 5, "description": "x", "effects": [{"kind": "reaction", "target": "block", "field": "reduction", "scale": 2}]}]})";
    std::vector<MilestoneSpec> milestones;
    std::string error;
    test.IsTrue(LoadMilestones(json, "milestones.json", catalog, milestones, error) && milestones.size() == 5, "milestones load: " + error);
    if (milestones.size() != 5)
    {
        return;
    }
    ItemSpec sword;
    sword.id = "sword";
    sword.slot = "mainHand";
    sword.proficiency = "blade";
    sword.hasAction = true;
    sword.action = Blow(10.0);
    UnitSpec unit = MakeUnit(1, {});
    unit.slots = {"mainHand"};
    unit.proficiencies = {"blade"};
    Equip(unit, sword);
    test.IsTrue(ApplyMilestone(unit, milestones[0]) && unit.actions[0].damage == 15.0, "a share is added to the weapon in hand");
    test.IsTrue(ApplyMilestone(unit, milestones[1]) && unit.actions[0].range == 2.0 && unit.actions[0].push == 0.0, "mastery depends on the weapon type");
    test.IsTrue(ApplyMilestone(unit, milestones[2]) && unit.health == 60.0 && unit.passives.size() == 1, "stats and passives apply");
    test.IsTrue(ApplyMilestone(unit, milestones[3]) && unit.actions.size() == 2 && unit.actions[1].cost == 0 && unit.actions[1].oncePerTurn, "a copy has its own cost");
    test.IsTrue(!ApplyMilestone(unit, milestones[4]), "without a shield there is no block to improve");

    const auto fails = [&](const std::string& from, const std::string& to, const std::string& expected)
    {
        std::string broken = json;
        broken.replace(broken.find(from), from.size(), to);
        std::string message;
        test.IsTrue(!LoadMilestones(broken, "milestones.json", catalog, milestones, message) && message == expected,
            "expected \"" + expected + "\", got \"" + message + "\"");
    };
    fails("\"field\": \"damage\"", "\"field\": \"damge\"", "milestones.json:2: nothing called \"damge\" to change");
    fails("\"needs\": \"spec\"", "\"needs\": \"spce\"", "milestones.json:3: \"mastery\" needs \"spce\", which must come before it");
    fails("\"pool\": \"fighter\"", "\"pool\": \"figther\"", "milestones.json:2: unknown pool \"figther\"");
}
}

void AddMilestoneTests(std::vector<SelfTestEntry>& entries)
{
    entries.push_back({"Kills can reward", KillsCanReward});
    entries.push_back({"Hurt units can fight back", HurtUnitsCanFightBack});
    entries.push_back({"Movement can be punished", MovementCanBePunished});
    entries.push_back({"Guards protect", GuardsProtect});
    entries.push_back({"Shields can do more", ShieldsCanDoMore});
    entries.push_back({"Lingering damage can spread", LingeringDamageCanSpread});
    entries.push_back({"Special shots and blows", SpecialShotsAndBlows});
    entries.push_back({"Damage types differ", DamageTypesDiffer});
    entries.push_back({"Damage types leave marks", DamageTypesLeaveMarks});
    entries.push_back({"Assists count as kills", AssistsCountAsKills});
    entries.push_back({"Analyzing helps the next attack", AnalyzingHelpsTheNextAttack});
    entries.push_back({"Milestones change units", MilestonesChangeUnits});
}
}
