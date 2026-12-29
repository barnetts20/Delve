#pragma once

#include "DelveCore/Api.h"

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
    Challenge   // nearby enemies must attack the user if they can
};

struct ActionSpec
{
    std::string id;
    ActionKind kind = ActionKind::Projectile;
    int cost = 1;
    bool oncePerTurn = false;
    bool ignoresChallenge = false; // for boss abilities that pick their own target
    double range = 0.0;     // meters; for melee, measured from edge to edge
    double damage = 0.0;    // per projectile, hit or hazard tick
    int count = 1;          // projectiles
    double coneScale = 1.0; // multiplies the aim cone from Perception
    double push = 0.0;      // meters
    double amount = 0.0;    // shield points, or the share of health restored by HelpUp
    double radius = 0.0;    // hazard or challenge size, or half the width of a raised wall
    int rounds = 0;         // how long a hazard lasts
};

enum class ReactionKind
{
    None,
    Self,          // any hit on self
    SelfProjectile, // only projectile hits on self
    SelfOrAlly     // any hit on self or an ally in range
};

struct ReactionSpec
{
    ReactionKind kind = ReactionKind::None;
    double reduction = 0.0;
    double range = 0.0;
};

struct UnitSpec
{
    std::string id;
    double health = 1.0;
    double moveMeters = 6.0;
    double perception = 10.0;
    double initiative = 0.0;
    int actionPoints = 3;
    double armor = 0.0;               // taken off every hit
    double carriedShieldHealth = 0.0; // 0 means no carried shield
    bool canBeHelpedUp = false;
    ReactionSpec reaction;
    std::vector<ActionSpec> actions;
};

struct UnitCatalog
{
    std::vector<UnitSpec> units;
    std::vector<std::string> testParty;
    std::vector<std::string> testEnemies;

    DELVECORE_API const UnitSpec* Find(std::string_view id) const;
};

// On failure, returns false and sets the error to "source:line: problem".
DELVECORE_API bool LoadUnitCatalog(std::string_view json, std::string_view source, UnitCatalog& out, std::string& error);
}
