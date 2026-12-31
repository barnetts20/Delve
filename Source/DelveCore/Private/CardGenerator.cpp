#include "DelveCore/CardGenerator.h"

#include "SpecReader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>

namespace delve
{
namespace
{
// The level that wakes each modifier, and the power a card has once it is awake.
constexpr std::array<int, 9> kWakeLevels{1, 1, 3, 5, 7, 10, 13, 16, 19};
constexpr std::array<double, 9> kPowerAwake{45.0, 45.0, 51.0, 57.0, 63.0, 69.0, 75.0, 82.0, 90.0};
constexpr double kSmallestStep = 3.0;     // power; anything less isn't worth a modifier
constexpr double kLeastCoreShare = 0.45;  // of what a card has at level 1
constexpr double kBuiltAroundChance = 0.35;
constexpr double kLeastCoreBuiltAround = 0.2;
constexpr double kStatChance = 0.35;
constexpr double kStatDiscount = 0.85;
constexpr double kSubclassChance = 0.1;
constexpr double kSubclassBonus = 0.1;
constexpr double kPartyChance = 0.7;

std::size_t Pick(RandomStream& random, std::size_t count)
{
    return std::min(count - 1, static_cast<std::size_t>(random.NextUnit() * static_cast<double>(count)));
}

template <typename Item>
const Item* PickWeighted(RandomStream& random, const std::vector<const Item*>& items)
{
    double total = 0.0;
    for (const Item* item : items)
    {
        total += item->weight;
    }
    double at = random.NextUnit() * total;
    for (const Item* item : items)
    {
        at -= item->weight;
        if (at < 0.0)
        {
            return item;
        }
    }
    return items.empty() ? nullptr : items.back();
}

// Enough digits to matter, and few enough to read.
double Tidy(double value)
{
    const double step = std::abs(value) >= 20.0 ? 1.0 : std::abs(value) >= 4.0 ? 0.5 : std::abs(value) >= 2.0 ? 0.1 : 0.05;
    return std::round(std::round(value / step) * step * 1000.0) / 1000.0;
}

bool IsWholeField(const std::string& field)
{
    return field == "pierces" || field == "dazes" || field == "count" || field == "fragments" || field == "rounds" || field == "lingerTurns" || field == "ignoresArmor";
}

double ValueAt(const ModifierChange& change, double roll)
{
    const double value = change.value.At(roll);
    return IsWholeField(change.field) ? std::round(value) : change.field == "arcDegrees" ? std::round(value / 10.0) * 10.0 : Tidy(value);
}

// A modifier with the strength it rolled.
struct Rolled
{
    const CardModifier* modifier = nullptr;
    double roll = 0.0;
    int wakesAt = 1;
    double points = 0.0;
    std::optional<Requirement> stat;
};

// The card so far, seen as prices.
struct Tally
{
    double core = 0.0;
    double targets = 1.0;   // how many the card reaches, compared with its base
    double extra = 0.0;     // points of modifiers that work on every target
};

double PriceOf(const CardModifier& modifier, double roll, const Tally& tally)
{
    const double own = modifier.flat.At(roll) + modifier.core.At(roll) * tally.core;
    const double wider = modifier.reach.At(roll) * (tally.core + tally.extra / std::max(1.0, tally.targets));
    return own * (modifier.perTarget ? tally.targets : 1.0) + wider;
}

void AddTo(Tally& tally, const CardModifier& modifier, double roll)
{
    const double own = modifier.flat.At(roll) + modifier.core.At(roll) * tally.core;
    tally.extra += modifier.perTarget ? own * tally.targets : 0.0;
    const double before = tally.targets;
    tally.targets += modifier.reach.At(roll);
    tally.extra *= tally.targets / before;
}

double SnapRoll(const CardModifier& modifier, double roll)
{
    if (modifier.steps == 1)
    {
        return 0.0;
    }
    return modifier.steps > 1 ? std::floor(roll * (modifier.steps - 1) + 1e-9) / (modifier.steps - 1) : roll;
}

// The strongest version that costs no more than this.
double RollFor(const CardModifier& modifier, const Tally& tally, double points)
{
    double low = 0.0;
    double high = 1.0;
    if (PriceOf(modifier, 1.0, tally) <= points)
    {
        return SnapRoll(modifier, 1.0);
    }
    for (int i = 0; i < 20; ++i)
    {
        const double middle = (low + high) * 0.5;
        (PriceOf(modifier, middle, tally) <= points ? low : high) = middle;
    }
    return SnapRoll(modifier, low);
}

ActionKind KindAfter(const CardBase& base, const std::vector<Rolled>& chosen)
{
    ActionKind kind = base.action.kind;
    for (const Rolled& rolled : chosen)
    {
        for (const ModifierChange& change : rolled.modifier->changes)
        {
            kind = change.mode == ModifierChange::Mode::Explosive ? ActionKind::Blast : kind;
        }
    }
    return kind;
}

// Whether two lists of needs could be met by the same unit. Only looks at classes; gear can always be combined.
bool CanCombine(const std::vector<Requirement>& a, const std::vector<Requirement>& b)
{
    for (const Requirement& one : a)
    {
        for (const Requirement& other : b)
        {
            const bool bothClass = one.kind == Requirement::Kind::Class && other.kind == Requirement::Kind::Class;
            if (bothClass && std::none_of(one.anyOf.begin(), one.anyOf.end(), [&other](const std::string& name)
                    { return std::find(other.anyOf.begin(), other.anyOf.end(), name) != other.anyOf.end(); }))
            {
                return false;
            }
        }
    }
    return true;
}

bool Suits(const CardModifier& modifier, const CardBase& base, const std::vector<Rolled>& chosen)
{
    const ActionKind kind = KindAfter(base, chosen);
    if (std::find(modifier.suits.begin(), modifier.suits.end(), kind) == modifier.suits.end() ||
        (!modifier.onlyBase.empty() && modifier.onlyBase != base.id) || !CanCombine(modifier.needs, base.needs))
    {
        return false;
    }
    return std::none_of(chosen.begin(), chosen.end(), [&modifier](const Rolled& other)
        { return other.modifier->group == modifier.group || other.modifier == &modifier; });
}

std::string FormatNumber(double value)
{
    char digits[32];
    std::snprintf(digits, sizeof(digits), "%.4g", std::round(value * 100.0) / 100.0);
    return digits;
}

std::string FillIn(const CardModifier& modifier, double roll)
{
    std::string text;
    for (std::size_t i = 0; i < modifier.text.size(); ++i)
    {
        if (modifier.text[i] != '{')
        {
            text += modifier.text[i];
            continue;
        }
        const std::size_t end = modifier.text.find('}', i);
        const std::string token = modifier.text.substr(i + 1, end - i - 1);
        const double value = ValueAt(modifier.changes[static_cast<std::size_t>(token[0] - '0')], roll);
        const bool isGain = token.find('+') != std::string::npos;
        const bool isLoss = token.find('-') != std::string::npos;
        const double shown = isGain ? value - 1.0 : isLoss ? 1.0 - value : std::abs(value);
        text += token.back() == '%' ? FormatNumber(std::round(shown * 100.0)) + "%" : FormatNumber(shown);
        i = end;
    }
    return text;
}

CardPart MakePart(const Rolled& rolled, const CardBase& base)
{
    CardPart part;
    part.text = FillIn(*rolled.modifier, rolled.roll);
    part.wakesAt = rolled.wakesAt;
    if (rolled.stat)
    {
        part.needs.push_back(*rolled.stat);
    }
    for (const ModifierChange& change : rolled.modifier->changes)
    {
        CardChange made;
        switch (change.mode)
        {
        case ModifierChange::Mode::Type:
            made.kind = CardChange::Kind::Type;
            made.type = change.type;
            break;
        case ModifierChange::Mode::OneShot: made.kind = CardChange::Kind::OneShot; break;
        case ModifierChange::Mode::Explosive: made.kind = CardChange::Kind::Explosive; break;
        default:
            made.field = change.field == "core" ? base.coreField : change.field;
            made.scale = change.mode == ModifierChange::Mode::Scale ? ValueAt(change, rolled.roll) : change.mode == ModifierChange::Mode::Set ? 0.0 : 1.0;
            made.add = change.mode == ModifierChange::Mode::Scale ? 0.0 : ValueAt(change, rolled.roll);
            break;
        }
        part.changes.push_back(std::move(made));
    }
    return part;
}

// "burning", "piercing shot", "of embers" becomes "burningPiercingShotOfEmbers".
std::string JoinName(const std::vector<std::string>& words)
{
    std::string id;
    bool startsWord = false;
    for (const std::string& word : words)
    {
        startsWord = !id.empty();
        for (const char c : word)
        {
            if (c == ' ' || c == '-')
            {
                startsWord = true;
                continue;
            }
            id += startsWord ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            startsWord = false;
        }
    }
    return id;
}

// The most expensive modifiers name the card.
std::string NameFor(const CardBase& base, std::vector<Rolled> chosen, RandomStream& random)
{
    std::stable_sort(chosen.begin(), chosen.end(), [](const Rolled& a, const Rolled& b) { return a.points > b.points; });
    std::vector<std::string> words;
    std::string after;
    for (const Rolled& rolled : chosen)
    {
        if (words.size() < 2 && !rolled.modifier->word.empty())
        {
            words.push_back(rolled.modifier->word);
        }
        else if (after.empty() && !rolled.modifier->after.empty() && chosen.size() >= 4)
        {
            after = rolled.modifier->after;
        }
    }
    words.push_back(base.nouns[Pick(random, base.nouns.size())]);
    if (!after.empty())
    {
        words.push_back(after);
    }
    return JoinName(words);
}

bool SuitsParty(const std::vector<Requirement>& needs, const std::vector<UnitSpec>& party)
{
    return std::any_of(party.begin(), party.end(), [&needs](const UnitSpec& unit)
        { return std::all_of(needs.begin(), needs.end(), [&unit](const Requirement& need) { return WhyNotMet(need, unit).empty(); }); });
}

// Whether some subclass could meet all of these with the right gear.
bool HasOwner(const std::vector<Requirement>& needs, const UnitCatalog& units)
{
    return std::any_of(units.units.begin(), units.units.end(), [&](const UnitSpec& unit)
    {
        return !unit.classId.empty() && std::all_of(needs.begin(), needs.end(), [&](const Requirement& need)
        {
            return WhyNotMet(need, unit).empty() || (need.kind == Requirement::Kind::Gear &&
                std::any_of(units.items.begin(), units.items.end(), [&](const ItemSpec& item)
                {
                    UnitSpec wearer = unit;
                    return Equip(wearer, item) && WhyNotMet(need, wearer).empty();
                }));
        });
    });
}

const CardBase* PickBase(const CardRules& rules, const CardOrder& order, bool forParty, RandomStream& random)
{
    std::vector<const CardBase*> fitting;
    for (const CardBase& base : rules.bases)
    {
        if ((order.base.empty() || base.id == order.base) && order.power <= base.mostPower &&
            (!forParty || SuitsParty(base.needs, *order.party)))
        {
            fitting.push_back(&base);
        }
    }
    return PickWeighted(random, fitting);
}
}

int AwakeModifiers(int level)
{
    return static_cast<int>(std::count_if(kWakeLevels.begin(), kWakeLevels.end(), [level](int wakes) { return wakes <= level; }));
}

double AwakePower(int level) { return kPowerAwake[static_cast<std::size_t>(std::max(1, AwakeModifiers(level)) - 1)]; }

double RollPower(int fightsWon, RandomStream& random)
{
    const double most = std::min(kMostPower, 41.0 + 2.0 * fightsWon);
    const double roll = random.NextUnit();
    return std::round(kLeastFound + (most - kLeastFound) * std::pow(roll, 1.3));
}

CardSpec GenerateCard(const CardRules& rules, const UnitCatalog& units, const CardOrder& order, RandomStream& random, CardReceipt* receipt)
{
    const bool forParty = order.party != nullptr && random.NextUnit() < kPartyChance;
    const CardBase* base = PickBase(rules, order, forParty, random);
    if (base == nullptr)
    {
        base = PickBase(rules, order, false, random);
    }
    CardSpec card;
    if (base == nullptr)
    {
        return card;
    }
    card.power = std::clamp(order.power, kStarterPower, base->mostPower);
    card.cost = base->costs[Pick(random, base->costs.size())];
    card.needs = base->needs;
    double bonus = 1.0 + base->bonus;

    // Now and then, a signature card for one subclass that could have used it anyway.
    if (random.NextUnit() < kSubclassChance)
    {
        std::vector<const UnitSpec*> owners;
        for (const UnitSpec& unit : units.units)
        {
            const bool canUse = !unit.classId.empty() && std::all_of(base->needs.begin(), base->needs.end(),
                [&unit](const Requirement& need) { return WhyNotMet(need, unit).empty(); });
            const bool isWanted = !forParty || std::any_of(order.party->begin(), order.party->end(), [&unit](const UnitSpec& member) { return member.id == unit.id; });
            if (canUse && isWanted)
            {
                owners.push_back(&unit);
            }
        }
        if (!owners.empty())
        {
            Requirement subclass;
            subclass.kind = Requirement::Kind::Subclass;
            subclass.anyOf.push_back(owners[Pick(random, owners.size())]->id);
            std::erase_if(card.needs, [](const Requirement& need) { return need.kind == Requirement::Kind::Class; }); // it says as much
            card.needs.push_back(std::move(subclass));
            bonus += kSubclassBonus;
        }
    }

    const auto rollStat = [&](Rolled& rolled)
    {
        if (rolled.modifier->canNeedStat && random.NextUnit() < kStatChance)
        {
            Requirement need;
            need.kind = Requirement::Kind::Stat;
            need.stat = rolled.modifier->stat;
            need.minimum = 11.0 + std::floor((card.power / 15.0 + 1.0) * random.NextUnit());
            rolled.stat = need;
        }
    };
    const auto options = [&](const std::vector<Rolled>& chosen, const Tally& tally, double least, double most, bool canBeDrawback)
    {
        std::vector<const CardModifier*> fitting;
        for (const CardModifier& modifier : rules.modifiers)
        {
            const double weakest = PriceOf(modifier, 0.0, tally);
            const double strongest = PriceOf(modifier, 1.0, tally);
            const bool fits = modifier.isDrawback ? canBeDrawback : weakest <= most && strongest >= least;
            if (!fits || !Suits(modifier, *base, chosen))
            {
                continue;
            }
            std::vector<Requirement> together = card.needs;
            together.insert(together.end(), modifier.needs.begin(), modifier.needs.end());
            if (modifier.needs.empty() || (forParty ? SuitsParty(together, *order.party) : HasOwner(together, units)))
            {
                fitting.push_back(&modifier);
            }
        }
        return fitting;
    };

    // What the card has at level 1: a core, and up to two modifiers that take a share of the points.
    const double first = std::min(card.power, kPowerAwake[0]) * card.cost * bonus;
    const std::size_t early = card.power < 32.0 ? (random.NextUnit() < 0.75 ? 1 : 2) : 2;
    std::vector<Rolled> chosen;
    Tally tally;
    tally.core = first;
    // Some cards are built around one big part, such as an explosion or shrapnel.
    const bool isBuiltAround = random.NextUnit() < kBuiltAroundChance;
    for (std::size_t i = 0; i < early; ++i)
    {
        const double share = isBuiltAround && i == 0 ? 0.36 + 0.24 * random.NextUnit() : 0.12 + (isBuiltAround ? 0.05 : 0.2) * random.NextUnit();
        const std::vector<const CardModifier*> fitting = options(chosen, tally, first * share * 0.5, first * share, i == 1);
        if (fitting.empty())
        {
            break;
        }
        Rolled rolled;
        rolled.modifier = PickWeighted(random, fitting);
        rolled.roll = rolled.modifier->isDrawback ? SnapRoll(*rolled.modifier, random.NextUnit()) : RollFor(*rolled.modifier, tally, first * share);
        rollStat(rolled);
        AddTo(tally, *rolled.modifier, rolled.roll);
        chosen.push_back(rolled);
    }
    // The core gets whatever is left. Prices depend on the core in turn, so close in on it.
    double low = first * (isBuiltAround ? kLeastCoreBuiltAround : kLeastCoreShare);
    double high = first * 1.6;
    const auto total = [&](double core)
    {
        Tally trial;
        trial.core = core;
        double points = core;
        for (Rolled& rolled : chosen)
        {
            rolled.points = PriceOf(*rolled.modifier, rolled.roll, trial) * (rolled.stat ? kStatDiscount : 1.0);
            points += rolled.points;
            AddTo(trial, *rolled.modifier, rolled.roll);
        }
        tally = trial;
        return points;
    };
    for (int i = 0; i < 30; ++i)
    {
        const double middle = (low + high) * 0.5;
        (total(middle) <= first ? low : high) = middle;
    }
    double spent = total(low);

    // The rest sleeps until a certain level. Each modifier adds as much as that level lets the card grow.
    std::size_t slot = 2;
    double carried = first - spent;
    for (; slot < kWakeLevels.size() && card.power - kPowerAwake[slot - 1] >= kSmallestStep; ++slot)
    {
        const double step = (std::min(card.power, kPowerAwake[slot]) - kPowerAwake[slot - 1]) * card.cost * bonus + carried;
        const std::vector<const CardModifier*> fitting = options(chosen, tally, step * 0.6, step, false);
        if (fitting.empty())
        {
            carried = step; // the next one gets it all
            continue;
        }
        Rolled rolled;
        rolled.modifier = PickWeighted(random, fitting);
        rollStat(rolled);
        rolled.roll = RollFor(*rolled.modifier, tally, step / (rolled.stat ? kStatDiscount : 1.0));
        rolled.points = PriceOf(*rolled.modifier, rolled.roll, tally) * (rolled.stat ? kStatDiscount : 1.0);
        rolled.wakesAt = kWakeLevels[slot];
        AddTo(tally, *rolled.modifier, rolled.roll);
        carried = step - rolled.points;
        spent += rolled.points;
        chosen.push_back(rolled);
    }

    // What nothing else could use makes the core stronger, as the last thing to wake.
    const CardModifier& stronger = rules.modifiers.front();
    const bool isUsed = std::any_of(chosen.begin(), chosen.end(), [&stronger](const Rolled& other) { return other.modifier == &stronger; });
    if (!isUsed && card.power > kPowerAwake[0] && chosen.size() < slot && carried > PriceOf(stronger, 0.0, tally))
    {
        Rolled rolled;
        rolled.modifier = &stronger;
        rolled.roll = RollFor(stronger, tally, carried);
        rolled.points = PriceOf(stronger, rolled.roll, tally);
        rolled.wakesAt = std::max(chosen.empty() ? 1 : chosen.back().wakesAt, kWakeLevels[std::max<std::size_t>(2, slot - 1)]);
        spent += rolled.points;
        chosen.push_back(rolled);
    }

    // With few modifiers to choose from, some points can be left. Then the card isn't as powerful as it was meant to be.
    const double reached = std::ceil(spent / card.cost / bonus);
    if (reached < card.power - 1.0)
    {
        card.power = std::max(kStarterPower, reached);
    }

    card.usesWeapon = base->usesWeapon;
    if (base->usesWeapon)
    {
        CardPart core;
        const double scale = Tidy(tally.core * base->corePerPoint);
        core.text = FormatNumber(scale) + " times the weapon's damage";
        core.changes.push_back({CardChange::Kind::Number, "damage", scale, 0.0});
        card.parts.push_back(std::move(core));
    }
    else
    {
        card.action = base->action;
        card.action.cost = card.cost;
        ChangeAction(card.action, base->coreField, 0.0, Tidy(base->coreStart + base->corePerPoint * tally.core));
    }
    for (const Rolled& rolled : chosen)
    {
        card.parts.push_back(MakePart(rolled, *base));
        for (const Requirement& need : rolled.modifier->needs)
        {
            // Nothing to add when the card already asks for as much, such as a gadget where a gadget or a gun would do.
            const bool isCovered = std::any_of(card.needs.begin(), card.needs.end(), [&need](const Requirement& has)
            {
                return has.kind == need.kind && !has.anyOf.empty() && std::all_of(has.anyOf.begin(), has.anyOf.end(),
                    [&need](const std::string& one) { return std::find(need.anyOf.begin(), need.anyOf.end(), one) != need.anyOf.end(); });
            });
            if (!isCovered)
            {
                card.needs.push_back(need); // counted from the start, so waking a part never makes the card unplayable
            }
        }
    }
    card.id = NameFor(*base, chosen, random);

    if (receipt != nullptr)
    {
        receipt->base = base->id;
        receipt->budget = card.power * card.cost * bonus;
        receipt->lines.clear();
        receipt->lines.push_back({"", tally.core, 1});
        for (const Rolled& rolled : chosen)
        {
            receipt->lines.push_back({rolled.modifier->id, rolled.points, rolled.wakesAt});
        }
    }
    return card;
}

std::vector<std::string> CheckCard(const CardSpec& card, const CardReceipt& receipt, const UnitCatalog& units)
{
    std::vector<std::string> problems;
    const auto check = [&problems](bool isFine, const char* problem)
    {
        if (!isFine)
        {
            problems.push_back(problem);
        }
    };
    double spent = 0.0;
    std::map<int, double> awake; // points by level
    for (const CardReceipt::Line& line : receipt.lines)
    {
        spent += line.points;
        awake[line.wakesAt] += line.points;
    }
    check(spent <= receipt.budget * 1.01, "costs more points than its budget");
    check(spent >= receipt.budget * 0.88, "wastes more than an eighth of its budget");
    check(spent - receipt.lines.front().points <= receipt.budget * 0.8, "is all modifiers and no core");
    check(!card.id.empty() && card.id.size() < 80, "has no usable name");

    double soFar = 0.0;
    int modifiers = 0;
    const double bonus = receipt.budget / (card.power * card.cost);
    for (const auto& [level, points] : awake)
    {
        soFar += points;
        modifiers += static_cast<int>(std::count_if(receipt.lines.begin(), receipt.lines.end(),
            [level](const CardReceipt::Line& line) { return line.wakesAt == level && !line.modifier.empty(); }));
        check(soFar <= AwakePower(level) * card.cost * bonus * 1.01, "is stronger at some level than that level allows");
        check(modifiers <= AwakeModifiers(level), "has more modifiers awake at some level than that level allows");
    }
    const double atStart = awake.count(1) > 0 ? awake.at(1) : 0.0;
    check(atStart >= std::min(kStarterPower, card.power) * card.cost * 0.98, "is weaker than a starter card at level 1");

    // Someone has to be able to use it, and use it for something.
    bool hasPlayer = false;
    for (const UnitSpec& unit : units.units)
    {
        const bool canOwn = !unit.classId.empty() && CanPutInDeck(card, unit);
        if (!canOwn)
        {
            continue;
        }
        UnitSpec equipped = unit;
        for (const ItemSpec& item : units.items)
        {
            const bool isAsked = std::any_of(card.needs.begin(), card.needs.end(), [&](const Requirement& need)
            {
                UnitSpec holder;
                holder.equipment.push_back(item);
                return need.kind == Requirement::Kind::Gear && !WhyNotMet(need, equipped).empty() && WhyNotMet(need, holder).empty();
            });
            if (isAsked)
            {
                Equip(equipped, item);
            }
        }
        hasPlayer = hasPlayer || WhyNotPlayable(card, equipped).empty();
    }
    check(hasPlayer, "can't be played by anyone");

    const std::string json = "{\"cards\": [" + WriteCard(card) + "]}";
    CardCatalog loaded;
    std::string error;
    const bool loads = LoadCards(json, "card", units, loaded, error);
    check(loads, "doesn't load again after saving");
    check(!loads || WriteCard(*loaded.cards.front()) == WriteCard(card), "changes when it is saved and loaded");
    return problems;
}

// Loading

namespace
{
bool ReadRolled(ObjectReader& owner, const char* name, RolledNumber& out)
{
    const JsonValue* list = owner.Optional(name, JsonValue::Type::Array, "a list of two numbers");
    if (list == nullptr)
    {
        return owner.Ok();
    }
    if (list->items.size() != 2 || list->items[0].type != JsonValue::Type::Number || list->items[1].type != JsonValue::Type::Number)
    {
        return owner.Fail(list->line, "\"" + std::string(name) + "\" must be a list of two numbers");
    }
    out = {list->items[0].number, list->items[1].number};
    return owner.Ok();
}

bool ReadBase(const JsonValue& value, std::string_view source, const UnitCatalog& units, CardBase& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    ReadNames(reader, "nouns", out.nouns);
    reader.Number("weight", out.weight, 0.0, 100.0, false);
    reader.Number("bonus", out.bonus, 0.0, 1.0, false);
    reader.Number("mostPower", out.mostPower, kStarterPower, kMostPower, false);
    reader.Flag("usesWeapon", out.usesWeapon);
    if (const JsonValue* costs = reader.Required("costs", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& cost : costs->items)
        {
            out.costs.push_back(static_cast<int>(cost.number));
        }
    }
    if (!ReadNeeds(reader, source, units, false, out.needs, error))
    {
        return false;
    }
    if (reader.Ok() && (out.nouns.empty() || out.costs.empty()))
    {
        return reader.Fail(value.line, "a base needs at least one noun and one cost");
    }
    if (out.usesWeapon)
    {
        reader.Choice<ActionKind>("kind", out.action.kind, kActionKinds);
        out.coreField = "damage";
        out.corePerPoint = 0.1;
        reader.Number("corePerPoint", out.corePerPoint, 0.01, 1.0, false); // more for a weapon that is weaker than the main one
        return reader.Finish();
    }
    const JsonValue* action = reader.Required("action", JsonValue::Type::Object, "an object");
    if (action == nullptr || !ReadAction(*action, source, out.action, error, false))
    {
        return false;
    }
    if (out.action.kind == ActionKind::Summon)
    {
        return reader.Fail(action->line, "generated cards can't summon yet");
    }
    reader.Text("coreField", out.coreField);
    reader.Number("corePerPoint", out.corePerPoint, 0.0, 100.0, true);
    reader.Number("coreStart", out.coreStart, -100.0, 100.0, false);
    ActionSpec any;
    if (reader.Ok() && !ChangeAction(any, out.coreField, 1.0, 0.0))
    {
        return reader.Fail(value.line, "nothing called \"" + out.coreField + "\" to change");
    }
    return reader.Finish();
}

bool ReadModifierChange(const JsonValue& value, std::string_view source, ModifierChange& out, std::string& error)
{
    using Mode = ModifierChange::Mode;
    ObjectReader reader(value, source, error);
    if (value.Find("damageType") != nullptr)
    {
        out.mode = Mode::Type;
        reader.Choice<DamageType>("damageType", out.type, kDamageTypes);
        return reader.Finish();
    }
    if (value.Find("becomes") != nullptr)
    {
        reader.Choice<Mode>("becomes", out.mode, {{"oneShot", Mode::OneShot}, {"explosive", Mode::Explosive}});
        return reader.Finish();
    }
    reader.Text("field", out.field);
    const char* mode = value.Find("scale") != nullptr ? "scale" : value.Find("set") != nullptr ? "set" : "add";
    out.mode = mode[0] == 's' ? (mode[1] == 'c' ? Mode::Scale : Mode::Set) : Mode::Add;
    ActionSpec any;
    if (reader.Ok() && value.Find(mode) == nullptr)
    {
        return reader.Fail(value.line, "a change needs \"scale\", \"add\" or \"set\"");
    }
    if (!ReadRolled(reader, mode, out.value))
    {
        return false;
    }
    // "core" stands for whatever the base's points buy.
    if (reader.Ok() && out.field != "core" && !ChangeAction(any, out.field, 1.0, 0.0))
    {
        return reader.Fail(value.line, "nothing called \"" + out.field + "\" to change");
    }
    return reader.Finish();
}

bool ReadModifier(const JsonValue& value, std::string_view source, const UnitCatalog& units, CardModifier& out, std::string& error)
{
    ObjectReader reader(value, source, error);
    if (!reader.Ok())
    {
        return false;
    }
    reader.Text("id", out.id);
    reader.Text("text", out.text);
    reader.Text("group", out.group);
    if (value.Find("word") != nullptr)
    {
        reader.Text("word", out.word);
    }
    if (value.Find("after") != nullptr)
    {
        reader.Text("after", out.after);
    }
    if (value.Find("onlyBase") != nullptr)
    {
        reader.Text("onlyBase", out.onlyBase);
    }
    if (value.Find("stat") != nullptr)
    {
        out.canNeedStat = true;
        reader.Choice<Stat>("stat", out.stat, kStats);
    }
    reader.Number("weight", out.weight, 0.0, 100.0, false);
    reader.Whole("steps", out.steps, 1, 20, false);
    reader.Flag("perTarget", out.perTarget);
    reader.Flag("isDrawback", out.isDrawback);
    std::vector<std::string> suits;
    ReadNames(reader, "suits", suits);
    for (const std::string& name : suits)
    {
        const auto kind = std::find_if(kActionKinds.begin(), kActionKinds.end(), [&name](const auto& entry) { return entry.first == name; });
        if (kind == kActionKinds.end())
        {
            return reader.Fail(value.line, "unknown kind of action \"" + name + "\"");
        }
        out.suits.push_back(kind->second);
    }
    if (!ReadNeeds(reader, source, units, false, out.needs, error) || !ReadRolled(reader, "flat", out.flat) || !ReadRolled(reader, "core", out.core) ||
        !ReadRolled(reader, "reach", out.reach))
    {
        return false;
    }
    if (const JsonValue* changes = reader.Required("changes", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& change : changes->items)
        {
            if (!ReadModifierChange(change, source, out.changes.emplace_back(), error))
            {
                return false;
            }
        }
    }
    for (std::size_t i = out.text.find('{'); reader.Ok() && i != std::string::npos; i = out.text.find('{', i + 1))
    {
        const bool isValid = i + 2 < out.text.size() && out.text[i + 1] >= '0' &&
            static_cast<std::size_t>(out.text[i + 1] - '0') < out.changes.size() && out.text.find('}', i) != std::string::npos;
        if (!isValid)
        {
            return reader.Fail(value.line, "the text of \"" + out.id + "\" names a change it doesn't have");
        }
    }
    return reader.Finish();
}
}

bool LoadCardRules(std::string_view json, std::string_view source, const UnitCatalog& units, CardRules& out, std::string& error)
{
    JsonValue root;
    if (!ParseJson(json, source, root, error))
    {
        return false;
    }
    CardRules loaded;
    ObjectReader reader(root, source, error);
    if (const JsonValue* bases = reader.Required("bases", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& base : bases->items)
        {
            if (!ReadBase(base, source, units, loaded.bases.emplace_back(), error))
            {
                return false;
            }
        }
    }
    if (const JsonValue* modifiers = reader.Required("modifiers", JsonValue::Type::Array, "a list"))
    {
        for (const JsonValue& modifier : modifiers->items)
        {
            if (!ReadModifier(modifier, source, units, loaded.modifiers.emplace_back(), error))
            {
                return false;
            }
        }
    }
    if (reader.Ok() && (loaded.bases.empty() || loaded.modifiers.empty() || loaded.modifiers.front().id != "stronger"))
    {
        return reader.Fail(root.line, "there must be at least one base, and the first modifier must be \"stronger\", which takes any points left over");
    }
    if (!reader.Finish())
    {
        return false;
    }
    out = std::move(loaded);
    return true;
}
}
