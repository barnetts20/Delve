#include "SelfTestContext.h"

#include "DelveCore/CardBench.h"
#include "DelveCore/CardGenerator.h"
#include "DelveCore/Cards.h"
#include "DelveCore/Combat.h"
#include "DelveCore/DelveRun.h"
#include "DelveCore/PlayerTurn.h"

#include <algorithm>
#include <string>
#include <utility>

namespace delve
{
namespace
{
const char* const kUnitsJson = R"({
  "items": [
    { "id": "mace", "slot": "mainHand", "proficiency": "blunt", "action": { "kind": "melee", "cost": 1, "range": 1, "damage": 10 } },
    { "id": "greatHammer", "slot": "mainHand", "proficiency": "blunt", "twoHanded": true, "action": { "kind": "melee", "cost": 2, "range": 1, "damage": 40 } },
    { "id": "rifle", "slot": "mainHand", "proficiency": "rifle", "tags": ["gun"], "action": { "kind": "projectile", "cost": 1, "range": 40, "damage": 4, "count": 3 } },
    { "id": "shield", "slot": "offHand", "proficiency": "shield", "carriedShieldHealth": 20 }
  ],
  "classes": [
    { "id": "fighter", "proficiencies": ["blunt", "shield", "rifle"], "slots": ["mainHand", "offHand"] },
    { "id": "sorcerer", "proficiencies": ["rifle"], "slots": ["mainHand"] }
  ],
  "units": [
    { "id": "defender", "class": "fighter", "health": 50, "moveMeters": 6, "perception": 10, "stats": { "strength": 15 }, "initiative": 20, "actionPoints": 3, "equipment": ["mace", "shield"], "actions": [] },
    { "id": "esper", "class": "sorcerer", "health": 30, "moveMeters": 6, "perception": 10, "initiative": 19, "actionPoints": 3, "equipment": ["rifle"], "actions": [] },
    { "id": "dummy", "health": 500, "moveMeters": 0, "perception": 10, "initiative": 1, "actionPoints": 1, "actions": [] },
    { "id": "brute", "health": 500, "moveMeters": 0, "perception": 10, "initiative": 0, "actionPoints": 1, "actions": [{ "id": "claw", "kind": "melee", "cost": 1, "range": 1, "damage": 20 }] },
    { "id": "image", "health": 5, "moveMeters": 0, "perception": 10, "initiative": 0, "actionPoints": 1, "isConstruct": true, "actions": [] }
  ],
  "testParty": ["defender"], "testEnemies": ["dummy"]
})";

const char* const kCardsJson = R"({
  "cards": [
    { "id": "brace", "action": { "kind": "shield", "cost": 1, "range": 0.1, "amount": 12 } },
    { "id": "anyBlow", "needs": [{ "gear": ["melee weapon"] }], "usesWeapon": true, "cost": 1, "parts": [
      { "text": "Harder", "changes": [{ "field": "damage", "scale": 2 }] },
      { "text": "Dazes", "needs": [{ "stat": "strength", "minimum": 15 }], "changes": [{ "field": "dazes", "add": 1 }] },
      { "text": "Pushes", "wakesAt": 5, "changes": [{ "field": "push", "add": 3 }] }] },
    { "id": "oneShot", "needs": [{ "gear": ["gun"] }], "usesWeapon": true, "cost": 1, "parts": [{ "text": "One shot", "changes": [{ "becomes": "oneShot" }] }] },
    { "id": "rifleShot", "needs": [{ "gear": ["rifle"] }], "action": { "kind": "projectile", "cost": 1, "range": 30, "damage": 9 } },
    { "id": "spell", "needs": [{ "class": ["sorcerer"] }], "action": { "kind": "mind", "cost": 1, "range": 20, "damage": 9 } },
    { "id": "stand", "needs": [{ "subclass": ["defender"] }, { "gear": ["shield"] }], "action": { "kind": "challenge", "cost": 1, "radius": 20, "amount": 15 } },
    { "id": "charge", "needs": [{ "gear": ["melee weapon"] }], "usesWeapon": true, "cost": 1, "parts": [{ "text": "Runs", "changes": [{ "field": "charge", "add": 8 }] }] },
    { "id": "nova", "action": { "kind": "blast", "cost": 1, "aroundUser": true, "range": 1, "radius": 4, "damage": 7 } },
    { "id": "bandage", "action": { "kind": "heal", "cost": 1, "range": 2, "amount": 10 } },
    { "id": "holyBlow", "needs": [{ "gear": ["melee weapon"] }], "usesWeapon": true, "cost": 1, "parts": [{ "text": "Holy", "changes": [{ "extraDamage": 8, "extraType": "holy" }] }] },
    { "id": "nightmare", "action": { "kind": "mind", "cost": 1, "range": 10, "damage": 9, "everyoneSeen": true } },
    { "id": "falseFriend", "action": { "kind": "mind", "cost": 1, "range": 10, "damage": 9, "turnsTarget": true } },
    { "id": "conjure", "action": { "kind": "summon", "cost": 1, "range": 10, "summons": "image" } },
    { "id": "shatter", "action": { "kind": "blast", "cost": 1, "range": 12, "radius": 1, "damage": 6, "coneScale": 0, "shattersSummon": true } },
    { "id": "prayer", "action": { "kind": "heal", "cost": 1, "range": 8, "radius": 8, "amount": 5, "repeats": 2 } }
  ],
  "decks": [{ "unit": "defender", "cards": { "brace": 10, "anyBlow": 15 } }]
})";

struct Content
{
    UnitCatalog units;
    CardCatalog cards;
};

Content Load(TestContext& test)
{
    Content content;
    std::string error;
    test.IsTrue(LoadUnitCatalog(kUnitsJson, "units.json", content.units, error), "units load: " + error);
    test.IsTrue(LoadCards(kCardsJson, "cards.json", content.units, content.cards, error), "cards load: " + error);
    return content;
}

// A unit whose deck holds nothing but one card.
UnitSpec With(const Content& content, const char* unit, const char* card)
{
    UnitSpec spec = *content.units.Find(unit);
    DeckSpec deck;
    deck.unit = unit;
    deck.cards.assign(static_cast<std::size_t>(kDeckSize), content.cards.Find(card));
    spec.deck = std::make_shared<const DeckSpec>(std::move(deck));
    return spec;
}

// An empty 20 by 10 m room. The aim cone has no width, so every shot goes where it is aimed.
CombatState Start(const std::vector<UnitSpec>& party, const Content& content, const Vec3& enemySpot, CombatEvents& events)
{
    Arena arena;
    arena.bounds = {0.0, 0.0, 20.0, 10.0};
    arena.obstacles.push_back({100, {10.0, 5.0, -0.1}, {10.0, 5.0, 0.1}});
    arena.partySpots = {{5.0, 5.0, 0.0}, {4.0, 8.0, 0.0}};
    arena.enemySpots = {enemySpot};
    CombatState state = StartCombat(arena, party, {*content.units.Find("dummy")}, {0.0, 10.0, 0.0, 0.0, 0.0}, 3);
    StartNextTurn(state, events);
    return state;
}

const Unit& Hero(const CombatState& state) { return state.units.front(); }

int HandSize(const Unit& unit)
{
    int cards = 0;
    for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
    {
        cards += unit.spec.actions[i].deckSlot >= 0 && unit.usesSpent[i] == 0 ? 1 : 0;
    }
    return cards;
}

std::size_t FirstCard(const Unit& unit)
{
    for (std::size_t i = 0; i < unit.spec.actions.size(); ++i)
    {
        if (unit.spec.actions[i].deckSlot >= 0 && unit.usesSpent[i] == 0)
        {
            return i;
        }
    }
    return 999;
}

void RequirementsComeInFourKinds(TestContext& test)
{
    const Content content = Load(test);
    const UnitSpec& defender = *content.units.Find("defender");
    const UnitSpec& esper = *content.units.Find("esper");
    const auto why = [&content](const char* card, const UnitSpec& unit) { return WhyNotPlayable(*content.cards.Find(card), unit); };

    test.IsTrue(why("brace", defender).empty() && why("brace", esper).empty(), "a generic card suits everyone");
    test.IsTrue(why("anyBlow", defender).empty(), "any melee weapon will do");
    test.IsTrue(why("anyBlow", esper) == "Needs equipment: melee weapon", "the missing gear is named, got \"" + why("anyBlow", esper) + "\"");
    test.IsTrue(why("rifleShot", esper).empty(), "a card can ask for one kind of weapon");
    test.IsTrue(why("oneShot", esper).empty(), "or for a tag that several kinds share");
    test.IsTrue(why("spell", esper).empty(), "a class card suits its class");
    test.IsTrue(why("spell", defender) == "Only for the Sorcerer class", "and nobody else, got \"" + why("spell", defender) + "\"");
    test.IsTrue(why("stand", defender).empty(), "a subclass card with gear suits its subclass");
    test.IsTrue(why("stand", esper) == "Only for the Defender", "and nobody else, got \"" + why("stand", esper) + "\"");

    UnitSpec rearmed = defender;
    test.IsTrue(Equip(rearmed, *content.units.FindItem("greatHammer")), "the hammer can be equipped");
    test.IsTrue(why("stand", rearmed) == "Needs equipment: shield", "all needs count, not just the first");

    test.IsTrue(CanPutInDeck(*content.cards.Find("oneShot"), defender), "a card for other gear can wait in the deck");
    test.IsTrue(!CanPutInDeck(*content.cards.Find("spell"), defender), "a card for another class can't");
    test.IsTrue(!CanPutInDeck(*content.cards.Find("stand"), esper), "nor one for another subclass");
}

void LowStatsAndLevelsOnlySleepParts(TestContext& test)
{
    const Content content = Load(test);
    const CardSpec& card = *content.cards.Find("anyBlow");
    UnitSpec unit = *content.units.Find("defender");
    ActionSpec action = MakeCardAction(card, unit);
    test.IsTrue(action.blocked.empty() && action.dazes == 1, "enough Strength wakes the daze");
    test.IsNear(action.push, 0.0, 1e-9, "the level 5 part sleeps at level 1");
    test.IsTrue(WhyAsleep(card.parts[2], unit) == "Wakes at level 5", "and says when it wakes");

    unit.level = 5;
    test.IsNear(MakeCardAction(card, unit).push, 3.0, 1e-9, "level 5 wakes it");

    unit.stats[static_cast<std::size_t>(Stat::Strength)] = 9.0;
    action = MakeCardAction(card, unit);
    test.IsTrue(action.blocked.empty() && action.dazes == 0, "too little Strength only costs the daze");
    test.IsNear(action.damage, 20.0, 1e-9, "the rest of the card still works");
    test.IsTrue(WhyAsleep(card.parts[1], unit) == "Needs 15 Strength, has 9", "the missing stat is named");
    const std::vector<std::string> lines = DescribeCard(card, unit);
    test.IsTrue(lines == std::vector<std::string>{"Needs equipment: melee weapon", "+ Harder", "Asleep: Dazes (Needs 15 Strength, has 9)", "+ Pushes"},
        "the card explains itself");
}

void WeaponCardsFollowTheWeapon(TestContext& test)
{
    const Content content = Load(test);
    UnitSpec unit = *content.units.Find("defender");
    test.IsNear(MakeCardAction(*content.cards.Find("anyBlow"), unit).damage, 20.0, 1e-9, "twice a 10 damage mace");
    unit.actions.front().damage = 15.0; // such as after a milestone
    test.IsNear(MakeCardAction(*content.cards.Find("anyBlow"), unit).damage, 30.0, 1e-9, "a better attack makes a better card");
    Equip(unit, *content.units.FindItem("greatHammer"));
    const ActionSpec heavy = MakeCardAction(*content.cards.Find("anyBlow"), unit);
    test.IsNear(heavy.damage, 40.0, 1e-9, "a 2 point weapon counts by the point");
    test.IsTrue(heavy.cost == 1, "and the card keeps its own cost");

    const ActionSpec single = MakeCardAction(*content.cards.Find("oneShot"), *content.units.Find("esper"));
    test.IsTrue(single.count == 1 && std::abs(single.damage - 12.0) < 1e-9, "three shots of 4 become one of 12");
}

void CardsAreDrawnAndSpent(TestContext& test)
{
    const Content content = Load(test);
    CombatEvents events;
    CombatState state = Start({With(content, "defender", "brace")}, content, {15.0, 5.0, 0.0}, events);
    test.IsTrue(HandSize(Hero(state)) == 2, "two cards at the start");

    const std::size_t card = FirstCard(Hero(state));
    test.IsTrue(UseAction(state, 1, card, {1, {}}, events), "a card is used like any action");
    test.IsTrue(!UseAction(state, 1, card, {1, {}}, events), "but only once");
    test.IsTrue(WhyNotUsable(Hero(state), card) == "Already played", "and says so");
    test.IsTrue(SpentCards(Hero(state)).size() == 1, "one card is spent, the other isn't");

    std::vector<int> hands;
    for (int turn = 2; turn <= 5; ++turn)
    {
        StartNextTurn(state, events); // the enemy's
        StartNextTurn(state, events);
        hands.push_back(HandSize(Hero(state)));
    }
    test.IsTrue(hands == std::vector<int>{1, 2, 2, 3}, "a new card on turns 3 and 5");
    test.IsTrue(std::count_if(events.begin(), events.end(), [](const CombatEvent& e) { return e.type == CombatEventType::CardDrawn; }) == 2,
        "each draw is announced");

    // With everything but one slot spent, only that card can come up.
    UnitSpec worn = With(content, "defender", "brace");
    for (int slot = 0; slot < kDeckSize; ++slot)
    {
        if (slot != 7)
        {
            worn.spentCards.push_back(slot);
        }
    }
    state = Start({worn}, content, {15.0, 5.0, 0.0}, events);
    test.IsTrue(HandSize(Hero(state)) == 1 && Hero(state).spec.actions[FirstCard(Hero(state))].deckSlot == 7, "spent cards never come up");

    // The order depends on the seed.
    UnitSpec mixed = *content.units.Find("defender");
    GiveStarterDeck(mixed, content.cards);
    test.IsTrue(mixed.deck != nullptr, "the starter deck is found");
    const auto firstHand = [&](std::uint64_t seed)
    {
        const CombatState fight = StartCombat(BuildRandomArena(1), {mixed}, {*content.units.Find("dummy")}, {0.0, 10.0, 0.0, 0.0, 0.0}, seed);
        std::vector<int> slots;
        for (const ActionSpec& action : Hero(fight).spec.actions)
        {
            if (action.deckSlot >= 0)
            {
                slots.push_back(action.deckSlot);
            }
        }
        return slots;
    };
    test.IsTrue(firstHand(1) == firstHand(1), "the same seed deals the same hand");
    test.IsTrue(firstHand(1) != firstHand(2) || firstHand(2) != firstHand(3), "other seeds deal others");
}

void CardsForOtherGearAreDeadDraws(TestContext& test)
{
    const Content content = Load(test);
    CombatEvents events;
    CombatState state = Start({With(content, "defender", "oneShot")}, content, {15.0, 5.0, 0.0}, events);
    const std::size_t card = FirstCard(Hero(state));
    test.IsTrue(HandSize(Hero(state)) == 2, "a card without its gear is still drawn");
    test.IsTrue(!CanUseAction(state, Hero(state), card), "but can't be played");
    test.IsTrue(WhyNotUsable(Hero(state), card) == "Needs equipment: gun", "and says what is missing");
    test.IsTrue(SpentCards(Hero(state)).empty(), "and isn't spent");
}

void CardsAreNeverUsedForFree(TestContext& test)
{
    const Content content = Load(test);
    CombatEvents events;
    CombatState state = Start({With(content, "defender", "bandage")}, content, {15.0, 5.0, 0.0}, events);
    state.units[0].health = 20.0;
    EndCombat(state, events);
    test.IsNear(Hero(state).health, 20.0, 1e-9, "healing cards aren't used up after the fight");
    test.IsTrue(SpentCards(Hero(state)).empty(), "so they are still there for the next one");
}

void NewCardEffectsWork(TestContext& test)
{
    const Content content = Load(test);
    CombatEvents events;
    CombatState state = Start({With(content, "defender", "charge")}, content, {11.0, 5.0, 0.0}, events);
    const double movement = Hero(state).movementLeft;
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {2, {}}, events), "a charge reaches 6 m");
    test.IsNear(state.units[1].health, 490.0, 1e-9, "and hits");
    test.IsTrue(GapBetween(state.units[0].body, state.units[1].body) <= 1.0, "right next to the target");
    test.IsNear(Hero(state).movementLeft, movement, 1e-9, "without using up movement");
    state = Start({With(content, "defender", "charge")}, content, {18.0, 5.0, 0.0}, events);
    test.IsTrue(!UseAction(state, 1, FirstCard(Hero(state)), {2, {}}, events), "but not 13 m");
    test.IsTrue(SpentCards(Hero(state)).empty(), "and a refused card isn't spent");

    state = Start({With(content, "defender", "nova"), *content.units.Find("esper")}, content, {7.0, 5.0, 0.0}, events);
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {1, {}}, events), "a nova needs no target");
    test.IsNear(Hero(state).health, 50.0, 1e-9, "it spares its user");
    test.IsNear(state.units[1].health, 23.0, 1e-9, "but not a friend close by");
    test.IsNear(state.units[2].health, 493.0, 1e-9, "nor an enemy");

    state = Start({With(content, "defender", "stand")}, content, {11.0, 5.0, 0.0}, events);
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {1, {}}, events), "a challenge card works");
    test.IsNear(Hero(state).shield, 15.0, 1e-9, "and shields its user");
    test.IsTrue(state.units[1].challengedBy == 1, "and challenges the enemy");
}

void TrickCardsWork(TestContext& test)
{
    const Content content = Load(test);
    CombatEvents events;
    CombatState state = Start({With(content, "defender", "holyBlow")}, content, {6.2, 5.0, 0.0}, events);
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {2, {}}, events), "a blow with something extra lands");
    test.IsNear(state.units[1].health, 482.0, 1e-9, "and does the weapon's 10 and 8 more");

    // Two enemies next to each other, and a third out of range.
    Arena arena;
    arena.bounds = {0.0, 0.0, 30.0, 10.0};
    arena.obstacles.push_back({100, {15.0, 5.0, -0.1}, {15.0, 5.0, 0.1}});
    arena.partySpots = {{5.0, 5.0, 0.0}};
    arena.enemySpots = {{11.0, 4.0, 0.0}, {11.0, 5.4, 0.0}, {25.0, 5.0, 0.0}};
    const auto three = [&](UnitSpec hero)
    {
        CombatState made = StartCombat(arena, {std::move(hero)},
            {*content.units.Find("brute"), *content.units.Find("dummy"), *content.units.Find("dummy")}, {0.0, 10.0, 0.0, 0.0, 0.0}, 3);
        StartNextTurn(made, events);
        return made;
    };
    state = three(With(content, "defender", "nightmare"));
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {1, {}}, events), "a nightmare needs no target");
    test.IsTrue(state.units[1].health == 491.0 && state.units[2].health == 491.0, "it strikes every enemy in sight");
    test.IsNear(state.units[3].health, 500.0, 1e-9, "but nobody beyond its range");

    state = three(With(content, "defender", "falseFriend"));
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {2, {}}, events), "a turned enemy is struck");
    test.IsNear(state.units[1].health, 491.0, 1e-9, "first by the card");
    test.IsNear(state.units[2].health, 480.0, 1e-9, "then it claws its neighbor");
    test.IsTrue(!state.units[2].hurtBy.empty() && state.units[2].hurtBy.back().sourceId == 1, "and the user gets the credit");

    // The double goes off too, wherever it stands.
    UnitSpec illusionist = With(content, "defender", "shatter");
    DeckSpec deck = *illusionist.deck;
    deck.cards[0] = content.cards.Find("conjure");
    illusionist.deck = std::make_shared<const DeckSpec>(deck);
    state = three(illusionist);
    const auto image = std::find_if(state.units.begin(), state.units.end(), [](const Unit& unit) { return unit.summonerId == 1; });
    test.IsTrue(image != state.units.end(), "a card that summons brings its construct along");
    if (image == state.units.end())
    {
        return;
    }
    const int imageId = image->id;
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {kNoCreature, {11.0, 5.4, 0.0}}, events), "it works without a double");
    test.IsNear(state.units[2].health, 494.0, 1e-9, "once");
    state = three(illusionist);
    Unit& standing = *FindUnit(state, imageId);
    standing.standing = true;
    standing.health = 5.0;
    standing.body.feet = {11.8, 5.4, 0.0};
    state.world.creatures.push_back(standing.body);
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {kNoCreature, {11.0, 5.4, 0.0}}, events), "and with one");
    test.IsNear(state.units[2].health, 488.0, 1e-9, "twice");
    test.IsTrue(!standing.standing, "which uses the double up");

    // A prayer goes on by itself.
    state = Start({With(content, "defender", "prayer")}, content, {15.0, 5.0, 0.0}, events);
    state.units[0].health = 20.0;
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {1, {}}, events), "a prayer heals");
    const auto nextTurn = [&]
    {
        StartNextTurn(state, events);
        StartNextTurn(state, events);
    };
    nextTurn();
    nextTurn();
    test.IsNear(Hero(state).health, 35.0, 1e-9, "at once and on the next two turns");
    nextTurn();
    test.IsNear(Hero(state).health, 35.0, 1e-9, "and then it is over");
    test.IsTrue(UseAction(state, 1, FirstCard(Hero(state)), {1, {}}, events), "another prayer");
    state.units[0].lingering.push_back({2, 1.0, 1, DamageType::Heat});
    nextTurn();
    nextTurn();
    test.IsNear(Hero(state).health, 39.0, 1e-9, "stops once its user loses health");
}

void FragmentsFlyOut(TestContext& test)
{
    const Content content = Load(test);
    ActionSpec bomb;
    bomb.id = "bomb";
    bomb.kind = ActionKind::Blast;
    bomb.cost = 1;
    bomb.range = 20.0;
    bomb.radius = 0.5;
    bomb.damage = 10.0;
    bomb.coneScale = 0.0;
    bomb.fragments = 24;
    bomb.fragmentShare = 0.5;
    UnitSpec thrower = *content.units.Find("defender");
    thrower.actions = {bomb};
    // One enemy close to the bomb, one far, one behind a wall, one out of reach.
    Arena arena;
    arena.bounds = {0.0, 0.0, 40.0, 20.0};
    arena.obstacles.push_back({100, {20.0, 10.0, -0.1}, {20.0, 10.0, 0.1}});
    arena.obstacles.push_back({101, {15.0, 13.0, 1.5}, {2.0, 0.2, 1.5}});
    arena.partySpots = {{3.0, 10.0, 0.0}};
    arena.enemySpots = {{16.5, 10.0, 0.0}, {15.0, 5.0, 0.0}, {15.0, 14.5, 0.0}, {27.0, 10.0, 0.0}};
    double caughtClose = 0.0;
    double caughtFar = 0.0;
    double hidden = 0.0;
    double outside = 0.0;
    for (int seed = 0; seed < 60; ++seed)
    {
        const UnitSpec& dummy = *content.units.Find("dummy");
        CombatState state = StartCombat(arena, {thrower}, {dummy, dummy, dummy, dummy}, {0.0, 10.0, 0.0, 0.0, 0.0}, static_cast<std::uint64_t>(seed));
        CombatEvents events;
        StartNextTurn(state, events);
        test.IsTrue(UseAction(state, 1, 0, {kNoCreature, {15.0, 10.0, 0.0}}, events), "the bomb goes off");
        caughtClose += 500.0 - state.units[1].health;
        caughtFar += 500.0 - state.units[2].health;
        hidden += 500.0 - state.units[3].health;
        outside += 500.0 - state.units[4].health;
        test.IsTrue(std::count_if(events.begin(), events.end(), [](const CombatEvent& event) { return event.type == CombatEventType::ShotFired; }) == 24,
            "every fragment is an event of its own");
    }
    test.IsTrue(caughtClose > 2.0 * caughtFar && caughtFar > 0.0, "whoever is close catches more fragments");
    test.IsNear(hidden, 0.0, 1e-9, "a wall stops them");
    test.IsNear(outside, 0.0, 1e-9, "and so does distance");
}

void FoundCardsComeFirst(TestContext& test)
{
    const Content content = Load(test);
    UnitSpec unit = With(content, "defender", "brace");
    DeckSpec deck = *unit.deck;
    CardSpec found = *content.cards.Find("nova");
    found.power = 50.0;
    deck.cards[7] = std::make_shared<const CardSpec>(found);
    unit.deck = std::make_shared<const DeckSpec>(deck);
    for (int seed = 0; seed < 20; ++seed)
    {
        Arena arena;
        arena.bounds = {0.0, 0.0, 20.0, 10.0};
        arena.partySpots = {{5.0, 5.0, 0.0}};
        arena.enemySpots = {{15.0, 5.0, 0.0}};
        const CombatState state = StartCombat(arena, {unit}, {*content.units.Find("dummy")}, {0.0, 10.0, 0.0, 0.0, 0.0}, static_cast<std::uint64_t>(seed));
        const std::vector<ActionSpec>& actions = Hero(state).spec.actions;
        test.IsTrue(std::any_of(actions.begin(), actions.end(), [](const ActionSpec& action) { return action.deckSlot == 7; }), "a found card is in the opening hand");
    }
}

void SpentCardsStayGoneUntilRestored(TestContext& test)
{
    const Content content = Load(test);
    DelveSettings settings;
    settings.enemyGroups = {{*content.units.Find("dummy")}};
    settings.restoreEvery = 2;
    DelveRun run = StartRun({With(content, "defender", "brace")}, settings, {4.0, 10.0, 0.07, 0.25, 12.0}, 5);
    const auto winWithOneCard = [&run, &test](std::size_t spentBefore)
    {
        RunFight fight = NextFight(run);
        test.IsTrue(fight.state.units[0].spec.spentCards.size() == spentBefore, std::to_string(spentBefore) + " cards were gone already");
        CombatEvents events;
        StartNextTurn(fight.state, events);
        UseAction(fight.state, 1, FirstCard(Hero(fight.state)), {1, {}}, events);
        fight.state.units[0].health = 30.0;
        fight.state.units[1].standing = false;
        test.IsTrue(FinishFight(run, fight.state, events) == kPartyTeam, "the fight counts as won");
    };
    winWithOneCard(0);
    test.IsTrue(run.members[0].spentCards.size() == 1, "the played card stays gone, the unplayed one comes back");
    test.IsNear(run.members[0].health, 30.0, 1e-9, "wounds carry over");
    test.IsTrue(FightsUntilRestored(run) == 1, "one more fight until restoration");
    winWithOneCard(1);
    test.IsTrue(run.members[0].spentCards.empty(), "restoration brings the cards back");
    test.IsNear(run.members[0].health, 50.0, 1e-9, "and the health");
}

void CardDataIsChecked(TestContext& test)
{
    const Content content = Load(test);
    const auto fails = [&](const std::string& find, const std::string& replace, const std::string& expected)
    {
        std::string json = kCardsJson;
        json.replace(json.find(find), find.size(), replace);
        CardCatalog unused;
        std::string error;
        test.IsTrue(!LoadCards(json, "bad.json", content.units, unused, error), "bad cards are rejected: " + expected);
        test.IsTrue(error.find(expected) != std::string::npos, "error mentions \"" + expected + "\", got \"" + error + "\"");
    };
    fails(R"([{ "gear": ["gun"] }])", R"([{ "gear": ["gum"] }])", "nothing answers to \"gum\"");
    fails(R"([{ "class": ["sorcerer"] }])", R"([{ "stat": "strength", "minimum": 5 }])", "a stat can only be needed by a part");
    fails(R"("brace": 10)", R"("brace": 9)", "has 24 cards instead of 25");
    fails(R"("brace": 10)", R"("spell": 10)", "can't play \"spell\": Only for the Sorcerer class");
    fails(R"("needs": [{ "gear": ["gun"] }], "usesWeapon")", R"("needs": [{ "class": ["fighter"] }], "usesWeapon")", "it has to need one");
    fails(R"("field": "push")", R"("field": "pull")", "nothing called \"pull\" to change");
}

// A small set of rules, so these tests don't depend on the real prices.
const char* const kRulesJson = R"({
  "bases": [
    { "id": "shot", "nouns": ["shot"], "costs": [1, 2], "needs": [{ "gear": ["gun"] }], "usesWeapon": true, "kind": "projectile" },
    { "id": "strike", "nouns": ["strike"], "costs": [1], "needs": [{ "gear": ["melee weapon"] }], "usesWeapon": true, "kind": "melee" },
    { "id": "bolt", "nouns": ["bolt"], "costs": [1, 2], "needs": [{ "class": ["sorcerer"] }], "action": { "kind": "projectile", "cost": 1, "range": 20, "damage": 10 }, "coreField": "damage", "corePerPoint": 1 },
    { "id": "guard", "nouns": ["guard"], "costs": [1], "action": { "kind": "shield", "cost": 1, "range": 6, "amount": 10 }, "coreField": "amount", "corePerPoint": 0.8, "mostPower": 60 }
  ],
  "modifiers": [
    { "id": "stronger", "word": "mighty", "text": "{0+%} stronger", "group": "stronger", "suits": ["projectile", "melee", "blast", "shield"], "changes": [{ "field": "core", "scale": [1.05, 1.6] }], "core": [0.05, 0.6] },
    { "id": "burning", "word": "burning", "text": "Burns for {1%}", "group": "element", "suits": ["projectile", "melee", "blast"], "changes": [{ "damageType": "heat" }, { "field": "lingerShare", "set": [0.2, 0.8] }, { "field": "lingerTurns", "set": [2, 2] }], "core": [0.1, 0.5], "perTarget": true },
    { "id": "exploding", "word": "exploding", "text": "Explodes", "group": "shape", "suits": ["projectile"], "changes": [{ "becomes": "explosive" }, { "field": "radius", "set": [2, 3] }], "reach": [0.2, 0.6] },
    { "id": "pushing", "word": "slamming", "text": "Pushes {0} m", "group": "push", "suits": ["projectile", "melee", "blast"], "changes": [{ "field": "push", "add": [2, 6] }], "flat": [1.5, 5], "stat": "strength" },
    { "id": "stunning", "word": "stunning", "text": "Dazes", "group": "control", "suits": ["projectile", "melee", "blast"], "changes": [{ "field": "dazes", "add": [1, 1] }], "flat": [5, 5], "steps": 1, "perTarget": true },
    { "id": "blinding", "word": "blinding", "text": "Blinds", "group": "control", "suits": ["projectile", "melee", "blast"], "changes": [{ "field": "aimPenalty", "scale": [1.4, 2.5] }], "flat": [1.5, 5], "perTarget": true },
    { "id": "draining", "word": "draining", "text": "Heals for {0%}", "group": "drain", "suits": ["projectile", "melee", "blast"], "changes": [{ "field": "healSelfShare", "add": [0.1, 0.5] }], "core": [0.1, 0.5] },
    { "id": "sorcerous", "word": "sorcerous", "text": "{0+%} more range", "group": "distance", "suits": ["projectile", "melee", "blast"], "needs": [{ "class": ["sorcerer"] }], "changes": [{ "field": "range", "scale": [1.2, 1.2] }], "flat": [2, 2], "steps": 1 }
  ]
})";

CardRules LoadRules(TestContext& test, const Content& content)
{
    CardRules rules;
    std::string error;
    test.IsTrue(LoadCardRules(kRulesJson, "rules.json", content.units, rules, error), "rules load: " + error);
    return rules;
}

void GeneratedCardsFollowTheRules(TestContext& test)
{
    const Content content = Load(test);
    const CardRules rules = LoadRules(test, content);
    RandomStream random(3, StreamId::Loot);
    int mostParts = 0;
    for (int i = 0; i < 3000; ++i)
    {
        CardOrder order;
        order.power = kStarterPower + i % 66;
        CardReceipt receipt;
        const CardSpec card = GenerateCard(rules, content.units, order, random, &receipt);
        for (const std::string& problem : CheckCard(card, receipt, content.units))
        {
            test.IsTrue(false, card.id + " " + problem);
            return;
        }
        mostParts = std::max(mostParts, static_cast<int>(card.parts.size()));
    }
    test.IsTrue(mostParts >= 6, "powerful cards have many parts");

    RandomStream again(9, StreamId::Loot);
    RandomStream same(9, StreamId::Loot);
    test.IsTrue(WriteCard(GenerateCard(rules, content.units, {}, again)) == WriteCard(GenerateCard(rules, content.units, {}, same)),
        "the same seed gives the same card");
    test.IsTrue(AwakeModifiers(1) == 2 && AwakeModifiers(5) == 4 && AwakeModifiers(20) == 9, "the levels wake modifiers on schedule");
    test.IsNear(AwakePower(10), 69.0, 1e-9, "and let the card use that much power");
}

void FoundCardsSuitTheParty(TestContext& test)
{
    const Content content = Load(test);
    const CardRules rules = LoadRules(test, content);
    DelveSettings settings;
    settings.enemyGroups = {{*content.units.Find("dummy")}};
    settings.foundCards = &rules;
    settings.units = &content.units;
    DelveRun run = StartRun({With(content, "defender", "brace")}, settings, {4.0, 10.0, 0.07, 0.25, 12.0}, 5);
    run.fightsWon = 12;
    const std::vector<CardOffer> offers = OfferCards(run, 3);
    test.IsTrue(offers.size() == 3, "there are three cards to choose from");
    for (const CardOffer& offer : offers)
    {
        test.IsTrue(WhyNotPlayable(*offer.card, run.party[offer.member]).empty(), "and each one can be played");
    }
    if (offers.empty())
    {
        return;
    }
    run.members[0].spentCards = {static_cast<int>(offers[0].slot)};
    TakeCard(run, offers[0]);
    test.IsTrue(run.party[0].deck->cards.size() == static_cast<std::size_t>(kDeckSize), "the deck keeps its size");
    test.IsTrue(run.party[0].deck->cards[offers[0].slot] == offers[0].card, "with the new card in it");
    const RunFight fight = NextFight(run);
    test.IsTrue(fight.state.units[0].spec.spentCards.size() == 1, "in a slot that is still spent");
    test.IsTrue(fight.state.units[0].spec.level == 7, "12 wins make level 7");
}

void TheBenchKnowsStrongFromWeak(TestContext& test)
{
    const Content content = Load(test);
    UnitCatalog units = content.units;
    // The bench borrows the usual party, so it needs units with those names.
    for (const char* name : {"specialist", "elementalist", "doctor"})
    {
        UnitSpec extra = *content.units.Find("esper");
        extra.id = name;
        units.units.push_back(extra);
    }
    units.enemyGroups.push_back({"Dummies", {"dummy", "dummy"}});
    CardBench bench(units, {4.0, 10.0, 0.07, 0.25, 12.0}, 6, 1);
    const auto shot = [](double scale)
    {
        CardSpec card;
        card.id = "test";
        card.usesWeapon = true;
        card.needs.push_back({Requirement::Kind::Gear, {"gun"}});
        card.parts.push_back({"", 1, {}, {{CardChange::Kind::Number, "damage", scale, 0.0}}});
        return card;
    };
    const double plain = bench.Measure(shot(1.0), "esper");
    const double strong = bench.Measure(shot(3.0), "esper");
    test.IsNear(plain, 10.0, 2.0, "a basic attack is worth about 10");
    test.IsNear(strong / plain, 3.0, 0.5, "and three times the damage about three times that");
}
}

void AddCardTests(std::vector<SelfTestEntry>& entries)
{
    entries.push_back({"Requirements come in four kinds", RequirementsComeInFourKinds});
    entries.push_back({"Low stats and levels only put parts to sleep", LowStatsAndLevelsOnlySleepParts});
    entries.push_back({"Weapon cards follow the weapon", WeaponCardsFollowTheWeapon});
    entries.push_back({"Cards are drawn and spent", CardsAreDrawnAndSpent});
    entries.push_back({"Cards for other gear are dead draws", CardsForOtherGearAreDeadDraws});
    entries.push_back({"Cards are never used for free", CardsAreNeverUsedForFree});
    entries.push_back({"New card effects work", NewCardEffectsWork});
    entries.push_back({"Spent cards stay gone until restored", SpentCardsStayGoneUntilRestored});
    entries.push_back({"Trick cards work", TrickCardsWork});
    entries.push_back({"Fragments fly out", FragmentsFlyOut});
    entries.push_back({"Found cards come first", FoundCardsComeFirst});
    entries.push_back({"Card data is checked", CardDataIsChecked});
    entries.push_back({"Generated cards follow the rules", GeneratedCardsFollowTheRules});
    entries.push_back({"Found cards suit the party", FoundCardsSuitTheParty});
    entries.push_back({"The bench knows strong from weak", TheBenchKnowsStrongFromWeak});
}
}
