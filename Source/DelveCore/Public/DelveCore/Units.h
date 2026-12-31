#pragma once

#include "DelveCore/Api.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace delve
{
enum class DamageType
{
    Plain, // physical, with nothing special about it
    Slash, // bleeds, on living targets without real armor
    Pierce, // ignores half of armor
    Blunt, // extra damage to carried shields
    // Armor counts half against the rest, and not at all against electric and psychic.
    Heat,  // burns for two turns
    Cold,  // each hit slows; four in a round freeze
    Electric, // jumps to a second target; twice as strong against energy shields
    Caustic,  // eats away armor
    Poison,   // only matters over time: ignores every defense and halves healing
    Psychic,
    Holy, // shields an ally of the attacker
    Count
};

using Resistances = std::array<double, static_cast<std::size_t>(DamageType::Count)>;

enum class ActionKind
{
    Projectile, // one or more shots through the aim cone
    Melee,      // hits one target within reach
    Shield,     // temporary shield on an ally or self
    Mark,       // allies aim better at one enemy
    RaiseWall,  // blocks shots until the user's next turn
    Hazard,     // damages anyone who starts a turn in the area or walks into it
    HelpUp,     // brings back a downed ally
    Challenge,  // nearby enemies must attack the user if they can
    Mind,       // damages one enemy the user can see; nothing blocks it, not even armor or shields
    Blast,      // lobbed over cover to a point, where it hits everyone nearby
    Shove,      // pushes an enemy from a distance
    Heal,       // restores health to one ally, or to every ally in a radius
    Empower,    // adds damage to an ally's next attack
    Rush,       // extra movement this turn, and extra damage on the next attack
    Hide,       // can't be targeted until revealed, and hits harder from hiding
    Suppress,   // enemies in an area aim and move worse
    Sanctuary,  // an area where the user's side takes less damage
    Catalyze,   // an enemy's lingering damage strikes once more, right away
    Summon,     // places a construct, such as a sentry or a decoy
    Analyze     // the party's next attack on one enemy does more damage
};

enum class ReactionKind
{
    None,
    Self,          // any hit on self
    SelfProjectile, // only projectile hits on self
    SelfOrAlly,    // any hit on self or an ally in range
    Block,         // any hit on self, while the carried shield holds
    Opportunity    // a free melee attack on an enemy leaving reach
};

struct ReactionSpec
{
    std::string id;
    ReactionKind kind = ReactionKind::None;
    double reduction = 0.0;
    double range = 0.0;
};

struct DeckSpec;
struct UnitSpec;

inline constexpr double kFragmentRange = 8.0; // meters

struct ActionSpec
{
    std::string id;
    std::string tag; // what milestones look for: the slot it comes from, or "cantrip"
    ActionKind kind = ActionKind::Projectile;
    DamageType damageType = DamageType::Plain;
    DamageType lingerType = DamageType::Plain; // Plain means the same as the hit
    int cost = 1;
    bool oncePerTurn = false;
    bool followsAttack = false; // only after another attack in the same turn, like an off-hand strike
    int usesPerFight = 0; // 0 means no limit
    int cooldown = 0;     // turns until it can be used again; 1 is the same as once per turn
    bool ignoresChallenge = false; // for boss abilities that pick their own target
    double range = 0.0;     // meters; for melee, measured from edge to edge
    double damage = 0.0;    // per projectile, hit or hazard tick
    int count = 1;          // projectiles
    double coneScale = 1.0; // multiplies the aim cone from Perception
    double push = 0.0;      // meters
    double amount = 0.0;    // what it gives: health, shield points, meters of movement or extra damage.
                            // For HelpUp it is a share of health, for Hide a multiplier, for Sanctuary a reduction,
                            // and for Challenge a shield for the user.
    double radius = 0.0;    // size of the area, or half the width of a raised wall
    int rounds = 0;         // how long a hazard lasts
    double arcDegrees = 0.0;   // melee: hits everyone within reach in this arc, allies too
    double behindScale = 1.0;  // melee: multiplies damage from behind
    bool ignoresArmor = false;
    double lingerShare = 0.0; // of the health a hit took, lost again over the turns that follow
    int lingerTurns = 0;
    double absorbedShare = 1.0; // how much armor, blocks and shields take off; blunt mastery halves it
    double streakShare = 0.0;   // extra damage for each earlier hit on the same target this turn
    double aimPenalty = 1.0;   // widens the target's aim cone until the user's next turn
    double moveScale = 1.0;    // shrinks the target's movement for as long
    double exposeScale = 1.0;  // for Mark and Suppress: the target takes this much more damage from the user's side
    double splashShare = 0.0;  // of a hit's damage, to the target's allies close by
    double splashRadius = 0.0;
    int fragments = 0;          // a blast throws this many out from its middle; they fly until something stops them
    double fragmentShare = 0.0; // of the blast's damage, done by each fragment
    double weakenShare = 0.0;  // each hit takes this much off the target's damage until the user's next turn, up to 45%
    int dazes = 0;             // action points a hurt target loses on its next turn, but never two turns running
    int pierces = 0;           // how many bodies a shot can go through
    double healAllyShare = 0.0; // of the damage done, to the most wounded ally close by
    double healSelfShare = 0.0;
    double alsoEmpowers = 0.0; // for Heal and Shield: extra damage on the ally's next attack
    bool needsCover = false;   // for Hide
    bool drawsFire = false;    // for Suppress: also challenges everyone it hits
    bool aroundUser = false;   // for Blast: centered on the user, who isn't hurt by it
    bool shattersSummon = false; // for Blast: something the user summoned goes off too, in the same way, and is used up
    bool everyoneSeen = false; // for Mind: every enemy in range that the user can see
    bool turnsTarget = false;  // for Mind: the target then attacks whoever is closest on its own side
    double extraDamage = 0.0;  // on top of each hit that hurts, with a type of its own; armor doesn't help against it
    DamageType extraType = DamageType::Plain;
    int repeats = 0;           // for Heal: happens again at the start of this many more turns, until the user loses health
    double charge = 0.0;       // for Melee: meters the user can run to reach the target, on top of its movement
    int deckSlot = -1;         // for cards: which one of the deck this is
    std::string blocked;       // why it can't be used at all, such as a card without its weapon
    std::string summons;
    std::shared_ptr<const UnitSpec> summonSpec; // filled in when the units are loaded
};

// Lasting effects that trigger on their own, mostly from milestones. What the value means is noted for each.
enum class PassiveKind
{
    // A kill counts for everyone who hurt the victim in the same round.
    KillStack,        // more damage per kill this fight, up to 4 kills
    KillPoint,        // a kill gives back this many action points, once per turn
    KillEmpower,      // a kill adds this share of a main weapon attack to the next attack
    KillHeal,         // a kill restores this share of maximum health
    KillChain,        // a kill hurts the nearest enemy for this share of the victim's maximum health
    Pain,             // more damage for each tenth of health missing
    SurviveOnce,      // survives one killing blow per fight, with this share of health
    SecondWind,       // once per fight, falling below 30% health restores this share
    Riposte,          // strikes back at an attacker within reach, once per round
    ExtraReaction,    // this many more reactions per round
    AmbushBleed,      // melee hits from hiding or from behind bleed for this share of the damage
    BleedBonus,       // more damage from behind to targets with lingering damage
    StayHidden,       // a kill from hiding doesn't reveal
    Execute,          // attacks from hiding kill anyone at or below this share of health
    StopMovement,     // opportunity attacks end the target's movement
    Interpose,        // takes a hit for an ally within 3 m, once per round
    WeakenChallenged, // enemies it has challenged do this much less damage
    LongChallenge,    // challenges last this many more rounds
    ShieldReturns,    // once per fight, a broken shield comes back with this share of its health
    Overwatch,        // attacks an enemy that ends a move in view, as a reaction
    LingerSpread,     // when a target dies, its lingering damage moves to every enemy within 4 m
    LingerVulnerable, // targets with its lingering damage take this much more from every hit
    Reflect,          // sends back this share of what its own reaction absorbed
    StartShield,      // starts fights with a shield worth this share of health
    ShieldRegen,      // regains this share of health as shield each turn, up to the starting shield
    StartShieldAllies,
    StartPoint,       // more action points on the first turn
    Overheal,         // healing past full becomes shield, up to this share of health
    DeathBlast,       // its constructs explode when destroyed, for this share of their maximum health
    Domino,           // pushing someone into another creature hurts both
    FlankWide,        // strikes from the side count as strikes from behind
    KnockDown,        // melee hits that take this share of a target's health daze it for 1 action point
    Overchannel       // the first cantrip each turn does this much more, and costs 2% of maximum health
};

enum class Stat
{
    Strength,
    Agility,
    Perception,
    Toughness,
    Intellect,
    Presence,
    Count
};

struct PassiveSpec
{
    PassiveKind kind = PassiveKind::KillStack;
    double value = 0.0;
};

// Something to equip: a weapon, armor, a shield or a gadget. It can give an action, protection or both.
struct ItemSpec
{
    std::string id;
    std::string slot;
    std::string alternateSlot; // used when the unit doesn't have the first one
    bool twoHanded = false;    // leaves no room in the off hand
    std::string proficiency; // what the user has to know to equip it
    std::vector<std::string> tags; // what cards can ask for, along with the id and proficiency
    bool hasAction = false;
    ActionSpec action; // has the item's id
    std::vector<ActionSpec> extraActions;
    std::optional<ReactionSpec> reaction;
    double armor = 0.0;
    double carriedShieldHealth = 0.0;
    double moveMeters = 0.0; // heavy gear takes some away
    Resistances resist{};
};

// What every subclass of a base class shares.
struct ClassSpec
{
    std::string id;
    std::optional<ReactionSpec> reaction;
    std::vector<ActionSpec> actions;
    std::vector<std::string> proficiencies;
    std::vector<std::string> slots;
};

struct UnitSpec
{
    std::string id;
    std::string classId;                    // empty for monsters
    std::vector<std::string> proficiencies; // from class and subclass together
    std::vector<std::string> slots;
    std::vector<ItemSpec> equipment;
    double health = 1.0;
    double moveMeters = 6.0;
    double perception = 10.0;
    std::array<double, static_cast<std::size_t>(Stat::Count)> stats{10.0, 10.0, 10.0, 10.0, 10.0, 10.0}; // Perception is above
    int level = 1;
    double initiative = 0.0;
    int actionPoints = 3;
    double armor = 0.0;               // taken off every hit
    double carriedShieldHealth = 0.0; // 0 means no carried shield
    double energyShield = 0.0;        // absorbs damage from every direction, and is back for the next fight
    Resistances resist{};             // share of each type that is stopped; negative for a weakness
    bool isLiving = true;             // others can't bleed or be poisoned
    bool canBeHelpedUp = false;
    bool isConstruct = false; // can't be healed, and doesn't keep a fight going
    std::vector<ReactionSpec> reactions; // from class and gear; only one can be used each round
    std::vector<ActionSpec> actions;
    std::vector<PassiveSpec> passives;
    std::shared_ptr<const DeckSpec> deck; // null without cards
    std::vector<int> spentCards;          // slots of the deck that are gone until it is restored
};

DELVECORE_API double StatOf(const UnitSpec& unit, Stat stat);

inline constexpr const char* kMainHand = "mainHand";
inline constexpr const char* kOffHand = "offHand";

// Enemies that show up together.
struct EnemyGroup
{
    std::string name;
    std::vector<std::string> units;
};

struct UnitCatalog
{
    std::vector<ItemSpec> items;
    std::vector<ClassSpec> classes;
    std::vector<UnitSpec> units;
    std::vector<std::string> testParty;
    std::vector<std::string> testEnemies;
    std::vector<EnemyGroup> enemyGroups;

    DELVECORE_API const UnitSpec* Find(std::string_view id) const;
    DELVECORE_API const ItemSpec* FindItem(std::string_view id) const;
    DELVECORE_API const ClassSpec* FindClass(std::string_view id) const;
};

// Puts an item in its slot, taking off whatever is in the way, along with everything that gave.
// Refused without the slot or the proficiency.
DELVECORE_API bool Equip(UnitSpec& unit, const ItemSpec& item);

// On failure, returns false and sets the error to "source:line: problem".
DELVECORE_API bool LoadUnitCatalog(std::string_view json, std::string_view source, UnitCatalog& out, std::string& error);
}
