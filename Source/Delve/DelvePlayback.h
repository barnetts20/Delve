#pragma once

#include "CoreMinimal.h"

#include "DelveCore/Combat.h"

/** A unit as the player currently sees it, which can be a moment behind the rules. */
struct FDelveShownUnit
{
	int32 Id = delve::kNoCreature;
	int32 Team = delve::kPartyTeam;
	FString Name;
	delve::Vec3 Feet;
	double FacingDegrees = 0.0;
	double Health = 0.0;
	double MaxHealth = 1.0;
	double Shield = 0.0;
	bool bOnField = true; // constructs wait off the field until they are summoned
	bool bStanding = true;
	bool bSneaking = false;
	bool bCarriesShield = false;
	double HitFlash = 0.0; // 1 right after a hit, fading to 0
	delve::Vec3 Lunge;     // a short step toward a melee target
};

struct FDelveTracer
{
	delve::Vec3 From;
	delve::Vec3 To;
	double Age = 0.0;
	double FlightTime = 0.1;
	bool bFromParty = true;
};

struct FDelveBlast
{
	delve::Vec3 Center;
	double Radius = 1.0;
	double Age = 0.0;
};

struct FDelveFloatingText
{
	delve::Vec3 At;
	FString Text;
	FLinearColor Color = FLinearColor::White;
	double Age = 0.0;
};

/**
 * The rules resolve a whole action at once and hand over a list of events. This plays that list back over time.
 * It only changes what is shown, never the fight itself.
 */
class FDelvePlayback
{
public:
	void Reset(const delve::CombatState& State);
	/** The state is only read for the names of actions, since cards add new ones during a fight. */
	void Play(const delve::CombatState& State, const delve::CombatEvents& Events);
	void Tick(double DeltaSeconds);

	/** Matches everything shown to the rules. Call when playback is done, to catch what events don't mention. */
	void SyncTo(const delve::CombatState& State);

	bool IsBusy() const { return Next < Queue.Num(); }
	const FDelveShownUnit* Find(int32 UnitId) const;
	FString NameOf(int32 UnitId) const;

	const TArray<FDelveShownUnit>& GetUnits() const { return Units; }
	const TArray<FDelveTracer>& GetTracers() const { return Tracers; }
	const TArray<FDelveBlast>& GetBlasts() const { return Blasts; }
	const TArray<FDelveFloatingText>& GetTexts() const { return Texts; }
	const TArray<FString>& GetLog() const { return Log; }

	/** 1 is normal speed. */
	double Speed = 1.0;

private:
	FDelveShownUnit* FindMutable(int32 UnitId);
	void Begin(const delve::CombatEvent& Event);
	void Advance(const delve::CombatEvent& Event, double Share);
	void AddText(int32 UnitId, const FString& Text, const FLinearColor& Color);
	void AddLog(const FString& Line);
	void LearnActionNames(const delve::CombatState& State);

	TArray<delve::CombatEvent> Queue;
	int32 Next = 0;
	bool bBegun = false;
	bool bShotInFlight = false;
	int32 VolleySize = 1;
	double Elapsed = 0.0;
	double Duration = 0.0;

	TArray<FDelveShownUnit> Units;
	TMap<int32, TArray<FString>> ActionNames;
	TArray<FDelveTracer> Tracers;
	TArray<FDelveBlast> Blasts;
	TArray<FDelveFloatingText> Texts;
	TArray<FString> Log;
};
