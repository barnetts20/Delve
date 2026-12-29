#pragma once

#include "DelveCore/Api.h"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace delve
{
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
    Summon      // places a construct, such as a sentry or a decoy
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

struct UnitSpec;

struct ActionSpec
{
    std::string id;
    ActionKind kind = ActionKind::Projectile;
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
                            // For HelpUp it is a share of health, for Hide a multiplier, for Sanctuary a reduction.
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
    bool needsCover = false;   // for Hide
    bool drawsFire = false;    // for Suppress: also challenges everyone it hits
    std::string summons;
    std::shared_ptr<const UnitSpec> summonSpec; // filled in when the units are loaded
};

// Something to equip: a weapon, armor, a shield or a gadget. It can give an action, protection or both.
struct ItemSpec
{
    std::string id;
    std::string slot;
    std::string alternateSlot; // used when the unit doesn't have the first one
    bool twoHanded = false;    // leaves no room in the off hand
    std::string proficiency; // what the user has to know to equip it
    bool hasAction = false;
    ActionSpec action; // has the item's id
    std::vector<ActionSpec> extraActions;
    std::optional<ReactionSpec> reaction;
    double armor = 0.0;
    double carriedShieldHealth = 0.0;
    double moveMeters = 0.0; // heavy gear takes some away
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
    double initiative = 0.0;
    int actionPoints = 3;
    double armor = 0.0;               // taken off every hit
    double carriedShieldHealth = 0.0; // 0 means no carried shield
    bool canBeHelpedUp = false;
    bool isConstruct = false; // can't be healed, and doesn't keep a fight going
    std::vector<ReactionSpec> reactions; // from class and gear; only one can be used each round
    std::vector<ActionSpec> actions;
};

inline constexpr const char* kMainHand = "mainHand";
inline constexpr const char* kOffHand = "offHand";

struct UnitCatalog
{
    std::vector<ItemSpec> items;
    std::vector<ClassSpec> classes;
    std::vector<UnitSpec> units;
    std::vector<std::string> testParty;
    std::vector<std::string> testEnemies;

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
