#include "SelfTestContext.h"

#include "DelveCore/AutoFight.h"
#include "DelveCore/CombatAi.h"
#include "DelveCore/PlayerTurn.h"

#include <memory>
#include <utility>

namespace delve
{
namespace
{
ActionSpec MakeAction(const char* id, ActionKind kind, double range, double damage)
{
    ActionSpec action;
    action.id = id;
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
    unit.initiative = initiative;
    unit.canBeHelpedUp = true;
    unit.actions = std::move(actions);
    return unit;
}

// One of every kind of action.
std::vector<ActionSpec> EveryAction()
{
    std::vector<ActionSpec> all{MakeAction("shot", ActionKind::Projectile, 25.0, 4.0), MakeAction("blow", ActionKind::Melee, 1.0, 6.0),
        MakeAction("shield", ActionKind::Shield, 6.0, 0.0), MakeAction("mark", ActionKind::Mark, 30.0, 0.0),
        MakeAction("wall", ActionKind::RaiseWall, 1.0, 0.0), MakeAction("fire", ActionKind::Hazard, 12.0, 3.0),
        MakeAction("helpUp", ActionKind::HelpUp, 0.8, 0.0), MakeAction("challenge", ActionKind::Challenge, 0.0, 0.0),
        MakeAction("mind", ActionKind::Mind, 20.0, 4.0), MakeAction("blast", ActionKind::Blast, 15.0, 5.0),
        MakeAction("shove", ActionKind::Shove, 12.0, 3.0), MakeAction("heal", ActionKind::Heal, 6.0, 0.0),
        MakeAction("groupHeal", ActionKind::Heal, 6.0, 0.0), MakeAction("bless", ActionKind::Empower, 8.0, 0.0),
        MakeAction("rush", ActionKind::Rush, 0.0, 2.0), MakeAction("hide", ActionKind::Hide, 3.0, 0.0),
        MakeAction("suppress", ActionKind::Suppress, 20.0, 0.0), MakeAction("sanctuary", ActionKind::Sanctuary, 0.0, 0.0),
        MakeAction("catalyze", ActionKind::Catalyze, 20.0, 0.0), MakeAction("summon", ActionKind::Summon, 6.0, 0.0),
        MakeAction("analyze", ActionKind::Analyze, 25.0, 0.0), MakeAction("charge", ActionKind::Melee, 1.0, 5.0),
        MakeAction("nova", ActionKind::Blast, 1.0, 3.0)};
    auto sentry = std::make_shared<UnitSpec>(MakeUnit(0, {}));
    sentry->id = "sentry";
    sentry->isConstruct = true;
    sentry->canBeHelpedUp = false;
    for (ActionSpec& action : all)
    {
        action.amount = 0.5;
        action.charge = action.id == "charge" ? 7.0 : 0.0;
        action.aroundUser = action.id == "nova";
        action.radius = action.id == "heal" || action.id == "shield" ? 0.0 : 1.5;
        action.rounds = 2;
        action.push = action.kind == ActionKind::Shove ? 2.0 : 0.0;
        action.lingerShare = action.kind == ActionKind::Projectile ? 0.5 : 0.0;
        action.lingerTurns = 2;
        action.usesPerFight = action.kind == ActionKind::Heal ? 3 : 0;
        action.cooldown = action.kind == ActionKind::Blast ? 2 : 0;
        action.oncePerTurn = action.kind != ActionKind::Projectile && action.kind != ActionKind::Melee;
        action.summons = action.kind == ActionKind::Summon ? "sentry" : "";
        action.summonSpec = action.kind == ActionKind::Summon ? sentry : nullptr;
    }
    return all;
}

// Plays the party with random clicks. Whatever the interface offers has to work, and whatever it refuses must have a reason.
void PlayersAreToldTheTruth(TestContext& test)
{
    UnitSpec hero = MakeUnit(10, EveryAction());
    hero.moveMeters = 14.0;
    hero.actionPoints = 8;
    const UnitSpec enemy = MakeUnit(5, {MakeAction("claws", ActionKind::Melee, 0.8, 4.0), MakeAction("spit", ActionKind::Projectile, 20.0, 3.0)});
    int offered = 0;
    int refused = 0;
    std::vector<int> used(hero.actions.size(), 0);
    for (std::uint64_t seed = 1; seed <= 12; ++seed)
    {
        CombatState state = StartCombat(BuildRandomArena(seed), {hero, hero, hero}, {enemy, enemy, enemy, enemy}, {4.0, 10.0, 0.07, 0.25, 12.0}, seed);
        RandomStream clicks(seed, StreamId::Loot);
        RandomStream preview(seed, StreamId::Preview);
        const auto pick = [&clicks](std::size_t count) { return static_cast<std::size_t>(clicks.NextUnit() * static_cast<double>(count)); };
        CombatEvents events;
        for (int turn = 0; turn < 60 && WinningTeam(state) == kNoTeam; ++turn)
        {
            const int id = StartNextTurn(state, events);
            if (id == kNoCreature)
            {
                break; // the last one fell as its turn began
            }
            if (FindUnit(state, id)->team == kEnemyTeam)
            {
                TakeAiTurn(state, id, preview, events);
                continue;
            }
            for (int click = 0; click < 25 && FindUnit(state, id)->standing && WinningTeam(state) == kNoTeam; ++click)
            {
                const Unit& unit = *FindUnit(state, id);
                const Vec3 spot{clicks.NextUnit() * 24.0, clicks.NextUnit() * 16.0, 0.0};
                if (click % 5 == 0)
                {
                    // Half the time, walk right up to someone, so touching actions get their turn.
                    const Vec3 beside = state.units[pick(state.units.size())].body.feet + Vec3{0.9, 0.0, 0.0};
                    MoveUnit(state, id, clicks.NextUnit() < 0.5 ? beside : spot, events);
                    continue;
                }
                if (unit.spec.actions.empty())
                {
                    break; // a construct
                }
                const std::size_t action = pick(unit.spec.actions.size());
                const Targeting targeting = TargetingOf(unit.spec.actions[action]);
                int targetId = targeting == Targeting::Self ? id : state.units[pick(state.units.size())].id;
                for (const Unit& other : state.units)
                {
                    // Anyone within touch is worth clicking on more often.
                    const bool isClose = other.id != id && GapBetween(unit.body, other.body) < 0.8;
                    targetId = targeting != Targeting::Self && isClose && clicks.NextUnit() < 0.5 ? other.id : targetId;
                }
                const ActionTarget target =
                    targeting == Targeting::Point ? ActionTarget{kNoCreature, unit.body.feet + (spot - unit.body.feet) * 0.4} : AimAt(state, id, action, targetId);
                const std::string reason = WhyNotTarget(state, id, action, target);
                const bool isShot = unit.spec.actions[action].kind == ActionKind::Projectile;
                CombatState after = state;
                const bool worked = UseAction(after, id, action, target, events);
                test.IsTrue(!reason.empty() || worked, "an offered action works: " + unit.spec.actions[action].id);
                test.IsTrue(reason.empty() || !worked || isShot, "a refused one doesn't: " + unit.spec.actions[action].id + ", " + reason);
                if (reason.empty())
                {
                    state = std::move(after);
                    ++offered;
                    ++used[action];
                }
                else
                {
                    ++refused;
                }
            }
        }
    }
    test.IsTrue(offered > 200 && refused > 200, "both cases came up often");
    for (std::size_t i = 0; i < used.size(); ++i)
    {
        test.IsTrue(used[i] > 0, "every kind of action was used: " + hero.actions[i].id);
    }
}

void ForecastsMatchTheRules(TestContext& test)
{
    ActionSpec volley = MakeAction("volley", ActionKind::Projectile, 25.0, 4.0);
    volley.count = 3;
    ActionSpec heal = MakeAction("heal", ActionKind::Heal, 6.0, 0.0);
    heal.amount = 8.0;
    Arena arena;
    arena.bounds = {0.0, 0.0, 20.0, 10.0};
    arena.obstacles.push_back({100, {10.0, 5.0, -0.1}, {10.0, 5.0, 0.1}});
    arena.partySpots = {{5.0, 5.0, 0.0}, {4.0, 7.0, 0.0}};
    arena.enemySpots = {{7.0, 5.0, 0.0}, {16.0, 5.0, 0.0}};
    CombatState state = StartCombat(arena, {MakeUnit(10, {volley, heal}), MakeUnit(1, {})}, {MakeUnit(1, {}), MakeUnit(0, {})}, {4.0, 10.0, 0.07, 0.25, 12.0}, 3);
    CombatEvents events;
    StartNextTurn(state, events);

    ActionForecast close(state, 1, 0, AimAt(state, 1, 0, 3), 1);
    close.AddSamples(100);
    const std::vector<ForecastOutcome> sure = close.Outcomes();
    test.IsTrue(sure.size() == 1 && sure[0].unitId == 3 && sure[0].hurtChance == 1.0, "a point-blank volley hurts its target every time");
    test.IsNear(sure.empty() ? 0.0 : sure[0].averageDamage, 12.0, 0.2, "with nearly every shot landing");

    FindUnit(state, 3)->health = 4.0;
    ActionForecast deadly(state, 1, 0, AimAt(state, 1, 0, 3), 1);
    deadly.AddSamples(50);
    test.IsTrue(!deadly.Outcomes().empty() && deadly.Outcomes()[0].downChance == 1.0, "a kill is forecast as one");

    FindUnit(state, 2)->health = 10.0;
    ActionForecast help(state, 1, 1, AimAt(state, 1, 1, 2), 1);
    help.AddSamples(5);
    test.IsTrue(help.Outcomes().size() == 1 && help.Outcomes()[0].averageHelp == 8.0, "healing is forecast too");

    CombatState untouched = state;
    UseAction(state, 1, 0, AimAt(state, 1, 0, 3), events);
    CombatEvents again;
    ActionForecast ignored(untouched, 1, 0, AimAt(untouched, 1, 0, 3), 9);
    ignored.AddSamples(30);
    UseAction(untouched, 1, 0, AimAt(untouched, 1, 0, 3), again);
    test.IsTrue(FindUnit(state, 3)->health == FindUnit(untouched, 3)->health && state.random.NextUInt32() == untouched.random.NextUInt32(),
        "forecasting doesn't change what really happens");
}

void WordsAreReadable(TestContext& test)
{
    test.IsTrue(DisplayName("longRifle") == "Long rifle" && DisplayName("mace") == "Mace" && DisplayName("").empty(), "names are split into words");
    for (const ActionSpec& action : EveryAction())
    {
        const std::string text = DescribeAction(action);
        test.IsTrue(text.size() > 15 && text.back() == '.', "every action has a description: " + action.id);
    }
    ActionSpec axe = MakeAction("greataxe", ActionKind::Melee, 1.2, 13.0);
    axe.damageType = DamageType::Slash;
    axe.arcDegrees = 140.0;
    test.IsTrue(DescribeAction(axe) == "13 slashing damage to everyone in a 140 degree arc, reach 1.2 m.", "got: " + DescribeAction(axe));

    CombatState state;
    Unit unit;
    unit.hidden = true;
    unit.lingering.push_back({2, 1.5, 2, DamageType::Slash});
    unit.lingering.push_back({2, 1.0, 2, DamageType::Slash});
    const std::vector<std::string> labels = StatusLabels(state, unit);
    test.IsTrue(labels.size() == 2 && labels[0] == "Hidden" && labels[1] == "Bleeding 2.5", "effects of the same kind are added up");
}
}

void AddPlayerTests(std::vector<SelfTestEntry>& entries)
{
    entries.push_back({"Players are told the truth", PlayersAreToldTheTruth});
    entries.push_back({"Forecasts match the rules", ForecastsMatchTheRules});
    entries.push_back({"Words are readable", WordsAreReadable});
}
}
