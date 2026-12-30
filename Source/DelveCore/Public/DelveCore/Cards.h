#pragma once

#include "DelveCore/Api.h"
#include "DelveCore/Units.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace delve
{
// Something a unit has to have before a card, or one part of a card, does anything. All of a card's needs must be met,
// and each one can be met in any of the ways it lists. A card without needs is generic: everyone can use it.
struct Requirement
{
    enum class Kind
    {
        Gear,     // holding or wearing something with this id, proficiency or tag
        Class,
        Subclass,
        Stat
    };
    Kind kind = Kind::Gear;
    std::vector<std::string> anyOf; // for all but Stat
    Stat stat = Stat::Strength;
    double minimum = 0.0;
};

// One change a card's part makes to its action. Exactly one of these shapes, depending on the kind.
struct CardChange
{
    enum class Kind
    {
        Number,    // scales, then adds to, a number
        Type,      // another damage type
        Extra,     // more damage of another type on every hit that hurts
        OneShot,   // all projectiles in one
        Explosive  // all projectiles in one that explodes; set a radius along with it
    };
    Kind kind = Kind::Number;
    std::string field;
    double scale = 1.0;
    double add = 0.0;
    DamageType type = DamageType::Plain;
};

// A modifier. Until its level and needs are met it sleeps, and the rest of the card works without it.
struct CardPart
{
    std::string text;
    int wakesAt = 1; // level
    std::vector<Requirement> needs;
    std::vector<CardChange> changes;
};

inline constexpr double kStarterPower = 25.0;

struct CardSpec
{
    std::string id;
    int cost = 1;
    double power = kStarterPower; // points per action point, once everything is awake; a basic attack is worth 10
    std::vector<Requirement> needs; // never a stat, so a card can't be dead because of a low one
    bool usesWeapon = false;        // starts from the basic attack of the weapon it needs, and gets stronger with it
    ActionSpec action;              // where it starts otherwise
    std::vector<CardPart> parts;
};

struct DeckSpec
{
    std::string unit;
    std::vector<std::shared_ptr<const CardSpec>> cards;
};

struct CardCatalog
{
    std::vector<std::shared_ptr<const CardSpec>> cards;
    std::vector<std::shared_ptr<const DeckSpec>> decks;

    DELVECORE_API std::shared_ptr<const CardSpec> Find(std::string_view id) const;
    DELVECORE_API std::shared_ptr<const DeckSpec> FindDeck(std::string_view unit) const;
};

inline constexpr int kDeckSize = 25;
inline constexpr int kStartingHand = 2;
inline constexpr int kTurnsPerDraw = 2;

DELVECORE_API bool LoadCards(std::string_view json, std::string_view source, const UnitCatalog& units, CardCatalog& out, std::string& error);

// The card as JSON, on one line, in the form LoadCards reads.
DELVECORE_API std::string WriteCard(const CardSpec& card);

// Why a requirement isn't met, in plain words. Empty when it is.
DELVECORE_API std::string WhyNotMet(const Requirement& need, const UnitSpec& unit);

// What stops this unit from playing a card. Empty when nothing does.
DELVECORE_API std::string WhyNotPlayable(const CardSpec& card, const UnitSpec& unit);

// Whether a card can be put in this unit's deck. Class and subclass never change, so a mismatch is refused.
// Gear does change, so a card for other gear is allowed, but can't be played until the gear is there.
DELVECORE_API bool CanPutInDeck(const CardSpec& card, const UnitSpec& unit);

// Why a part sleeps. Empty when it is awake.
DELVECORE_API std::string WhyAsleep(const CardPart& part, const UnitSpec& unit);

// The card as this unit would play it now, with every awake part worked in.
DELVECORE_API ActionSpec MakeCardAction(const CardSpec& card, const UnitSpec& unit);

// What the card asks for, then one line for each part, saying why it sleeps if it does.
DELVECORE_API std::vector<std::string> DescribeCard(const CardSpec& card, const UnitSpec& unit);

// Any one unit gets the starter deck made for it.
DELVECORE_API void GiveStarterDeck(UnitSpec& unit, const CardCatalog& cards);
}
