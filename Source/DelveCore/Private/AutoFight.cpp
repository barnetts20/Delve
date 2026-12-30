#include "DelveCore/AutoFight.h"

#include "DelveCore/CombatAi.h"

#include <algorithm>
#include <cmath>

namespace delve
{
namespace
{
FightReport PlayFight(CombatState& state, std::uint64_t seed, CombatEvents* log)
{
    RandomStream previewRandom(seed, StreamId::Preview);

    FightReport report;
    for (const Unit& unit : state.units)
    {
        if (!unit.spec.isConstruct)
        {
            report.units.push_back({unit.spec.id, unit.team});
        }
    }
    UnitReport ignored; // constructs come after everyone else and have no report of their own
    const auto unitReport = [&](int id) -> UnitReport&
    {
        const std::size_t index = static_cast<std::size_t>(id - 1);
        ignored.team = FindUnit(state, id)->team;
        return index < report.units.size() ? report.units[index] : ignored;
    };
    const auto creditFor = [&](int id) -> UnitReport&
    {
        const Unit* source = FindUnit(state, id);
        return unitReport(source->summonerId != kNoCreature ? source->summonerId : id);
    };

    CombatEvents events;
    while (WinningTeam(state) == kNoTeam)
    {
        events.clear();
        const int active = StartNextTurn(state, events);
        if (state.round > kFightRoundLimit)
        {
            break;
        }
        const Unit* unit = FindUnit(state, active);
        const bool isParty = unit != nullptr && unit->team == kPartyTeam && !unit->spec.isConstruct;
        if (unit != nullptr)
        {
            TakeAiTurn(state, active, previewRandom, events);
            report.partyTurns += isParty ? 1 : 0;
            report.partyActions += isParty ? unit->spec.actionPoints - unit->actionPoints : 0;
        }

        CombatEventType previous = CombatEventType::RoundStarted;
        for (const CombatEvent& happened : events)
        {
            const bool hasBoth = happened.sourceId != kNoCreature && happened.targetId != kNoCreature;
            switch (happened.type)
            {
            case CombatEventType::Moved:
                report.partyMoves += unitReport(happened.sourceId).team == kPartyTeam ? 1 : 0;
                break;
            case CombatEventType::ShotFired:
                ++report.projectiles;
                break;
            case CombatEventType::CreatureHit:
                if (hasBoth && FindUnit(state, happened.sourceId)->team == FindUnit(state, happened.targetId)->team)
                {
                    ++report.projectileAllyHits;
                }
                else if (previous == CombatEventType::ShotFired)
                {
                    ++report.projectileHits; // a melee hit has no shot before it
                }
                break;
            case CombatEventType::Damaged:
                unitReport(happened.targetId).damageTaken += happened.amount;
                if (hasBoth && FindUnit(state, happened.sourceId)->team != FindUnit(state, happened.targetId)->team)
                {
                    creditFor(happened.sourceId).damageDealt += happened.amount;
                }
                break;
            case CombatEventType::Healed:
                unitReport(happened.sourceId).healingDone += happened.amount;
                break;
            case CombatEventType::Reacted:
                unitReport(happened.sourceId).damagePrevented += happened.amount;
                break;
            case CombatEventType::Downed:
            case CombatEventType::Died:
                ++unitReport(happened.targetId).timesDowned;
                break;
            default:
                break;
            }
            previous = happened.type;
        }
        if (log != nullptr)
        {
            log->insert(log->end(), events.begin(), events.end());
        }
    }

    report.winner = WinningTeam(state);
    report.rounds = std::min(state.round, kFightRoundLimit);
    for (const Unit& unit : state.units)
    {
        unitReport(unit.id).healthShare = unit.health / unit.spec.health;
    }
    return report;
}
}

FightReport RunAutoFight(const Arena& arena, const std::vector<UnitSpec>& party, const std::vector<UnitSpec>& enemies,
    const AimTuning& aim, std::uint64_t seed, CombatEvents* log)
{
    CombatState state = StartCombat(arena, party, enemies, aim, seed);
    return PlayFight(state, seed, log);
}

DelveReport RunAutoDelve(const std::vector<UnitSpec>& party, const DelveSettings& settings, const AimTuning& aim, std::uint64_t seed)
{
    DelveReport report;
    for (const UnitSpec& member : party)
    {
        report.party.push_back({member.id, kPartyTeam});
    }
    DelveRun run = StartRun(party, settings, aim, seed);
    while (run.fightsWon < settings.fightLimit && !settings.enemyGroups.empty())
    {
        RunFight next = NextFight(run);
        const FightReport fight = PlayFight(next.state, next.seed, nullptr);
        report.rounds += fight.rounds;
        for (std::size_t i = 0; i < party.size(); ++i)
        {
            UnitReport& total = report.party[i];
            total.damageDealt += fight.units[i].damageDealt;
            total.damageTaken += fight.units[i].damageTaken;
            total.damagePrevented += fight.units[i].damagePrevented;
            total.healingDone += fight.units[i].healingDone;
            total.timesDowned += fight.units[i].timesDowned;
            report.cardsPlayed += static_cast<int>(SpentCards(next.state.units[i]).size() - next.state.units[i].spec.spentCards.size());
        }
        CombatEvents after;
        const int winner = fight.winner == kPartyTeam ? FinishFight(run, next.state, after) : kEnemyTeam;
        for (const CombatEvent& e : after)
        {
            if (e.type == CombatEventType::Healed)
            {
                report.party[static_cast<std::size_t>(e.sourceId - 1)].healingDone += e.amount;
            }
        }
        if (winner != kPartyTeam)
        {
            break;
        }
        for (int i = 0; i < settings.cardsPerWin && settings.foundCards != nullptr; ++i)
        {
            const std::vector<CardOffer> offers = OfferCards(run, 3);
            const auto best = std::max_element(offers.begin(), offers.end(),
                [](const CardOffer& a, const CardOffer& b) { return a.card->power < b.card->power; });
            if (best != offers.end())
            {
                TakeCard(run, *best);
            }
        }
    }
    report.fightsWon = run.fightsWon;
    return report;
}
}
