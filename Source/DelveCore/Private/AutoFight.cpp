#include "DelveCore/AutoFight.h"

#include "DelveCore/CombatAi.h"

#include <algorithm>
#include <cmath>

namespace delve
{
Arena BuildRandomArena(std::uint64_t seed)
{
    constexpr double kLength = 24.0;
    constexpr double kWidth = 16.0;
    constexpr int kCoverPieces = 9;

    Arena arena;
    arena.bounds = {0.0, 0.0, kLength, kWidth};
    arena.obstacles.push_back({100, {kLength * 0.5, kWidth * 0.5, -0.1}, {kLength * 0.5, kWidth * 0.5, 0.1}});
    arena.obstacles.push_back({101, {-0.1, kWidth * 0.5, 1.5}, {0.1, kWidth * 0.5, 1.5}});
    arena.obstacles.push_back({102, {kLength + 0.1, kWidth * 0.5, 1.5}, {0.1, kWidth * 0.5, 1.5}});
    arena.obstacles.push_back({103, {kLength * 0.5, -0.1, 1.5}, {kLength * 0.5, 0.1, 1.5}});
    arena.obstacles.push_back({104, {kLength * 0.5, kWidth + 0.1, 1.5}, {kLength * 0.5, 0.1, 1.5}});

    RandomStream random(seed, StreamId::Floor);
    std::vector<Vec3> centers;
    for (int attempt = 0; attempt < 200 && static_cast<int>(centers.size()) < kCoverPieces; ++attempt)
    {
        const Vec3 center{5.0 + random.NextUnit() * (kLength - 10.0), 1.5 + random.NextUnit() * (kWidth - 3.0), 0.0};
        const double yaw = std::floor(random.NextUnit() * 4.0) * 45.0;
        const double kind = random.NextUnit();
        if (std::any_of(centers.begin(), centers.end(), [&center](const Vec3& other) { return Length(other - center) < 2.8; }))
        {
            continue;
        }
        Vec3 half{0.15, 0.9, 0.5}; // waist-high wall
        if (kind > 0.75)
        {
            half = {0.4, 0.4, 1.4}; // pillar
        }
        else if (kind > 0.5)
        {
            half = {0.6, 0.6, 0.6}; // crate
        }
        arena.obstacles.push_back({110 + static_cast<int>(centers.size()), center + Vec3{0.0, 0.0, half.z}, half, yaw});
        centers.push_back(center);
    }

    for (int i = 0; i < 8; ++i)
    {
        const double depth = i < 4 ? 2.6 : 1.2;
        const double across = kWidth * 0.5 + ((i % 4) - 1.5) * 2.2 + (i < 4 ? 0.0 : 1.1);
        arena.partySpots.push_back({depth, across, 0.0});
        arena.enemySpots.push_back({kLength - depth, across, 0.0});
    }
    return arena;
}

FightReport RunAutoFight(const Arena& arena, const std::vector<UnitSpec>& party, const std::vector<UnitSpec>& enemies,
    const AimTuning& aim, std::uint64_t seed, CombatEvents* log)
{
    CombatState state = StartCombat(arena, party, enemies, aim, seed);
    RandomStream previewRandom(seed, StreamId::Preview);

    FightReport report;
    for (const Unit& unit : state.units)
    {
        report.units.push_back({unit.spec.id, unit.team});
    }
    const auto unitReport = [&report](int id) -> UnitReport& { return report.units[static_cast<std::size_t>(id - 1)]; };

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
        const bool isParty = unit != nullptr && unit->team == kPartyTeam;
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
                if (hasBoth && unitReport(happened.sourceId).team == unitReport(happened.targetId).team)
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
                if (hasBoth && unitReport(happened.sourceId).team != unitReport(happened.targetId).team)
                {
                    unitReport(happened.sourceId).damageDealt += happened.amount;
                }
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
