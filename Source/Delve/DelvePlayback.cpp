#include "DelvePlayback.h"

#include "DelveCore/PlayerTurn.h"
#include "DelveColors.h"
#include "DelveData.h"

using delve::CombatEvent;
using delve::CombatEventType;

namespace
{
	constexpr double WalkSpeed = 7.0;   // meters per second
	constexpr double BulletSpeed = 55.0;
	constexpr double TracerFade = 0.5;  // seconds
	constexpr double BlastFade = 0.6;
	constexpr double TextFade = 1.4;
	constexpr double LungeDistance = 0.45;
	constexpr int32 LogLines = 12;

	const FLinearColor DamageColor = DelveColors::Screen(1.0f, 0.45f, 0.38f);
	const FLinearColor HealColor = DelveColors::Screen(0.45f, 0.95f, 0.50f);
	const FLinearColor ShieldColor = DelveColors::Screen(0.50f, 0.78f, 1.0f);
	const FLinearColor StatusColor = DelveColors::Screen(1.0f, 0.85f, 0.45f);

	FString Rounded(double Value)
	{
		return FString::Printf(TEXT("%.0f"), FMath::Max(1.0, Value));
	}
}

void FDelvePlayback::Reset(const delve::CombatState& State)
{
	Queue.Reset();
	Next = 0;
	bBegun = false;
	Tracers.Reset();
	Blasts.Reset();
	Texts.Reset();
	Log.Reset();
	Units.Reset();
	ActionNames.Reset();

	TMap<FString, int32> Totals;
	for (const delve::Unit& Unit : State.units)
	{
		++Totals.FindOrAdd(DelveData::ToString(delve::DisplayName(Unit.spec.id)));
	}
	TMap<FString, int32> Counted;
	for (const delve::Unit& Unit : State.units)
	{
		FDelveShownUnit& Shown = Units.AddDefaulted_GetRef();
		Shown.Id = Unit.id;
		Shown.Team = Unit.team;
		Shown.Name = DelveData::ToString(delve::DisplayName(Unit.spec.id));
		if (Totals.FindRef(Shown.Name) > 1)
		{
			const int32 Number = ++Counted.FindOrAdd(Shown.Name);
			Shown.Name += FString::Printf(TEXT(" %d"), Number);
		}
	}
	LearnActionNames(State);
	SyncTo(State);
}

void FDelvePlayback::LearnActionNames(const delve::CombatState& State)
{
	for (const delve::Unit& Unit : State.units)
	{
		TArray<FString>& Names = ActionNames.FindOrAdd(Unit.id);
		while (Names.Num() < static_cast<int32>(Unit.spec.actions.size()))
		{
			Names.Add(DelveData::ToString(delve::DisplayName(Unit.spec.actions[static_cast<size_t>(Names.Num())].id)));
		}
	}
}

void FDelvePlayback::SyncTo(const delve::CombatState& State)
{
	for (const delve::Unit& Unit : State.units)
	{
		if (FDelveShownUnit* Shown = FindMutable(Unit.id))
		{
			Shown->Feet = Unit.body.feet;
			Shown->FacingDegrees = Unit.facingDegrees;
			Shown->Health = Unit.health;
			Shown->MaxHealth = Unit.spec.health;
			Shown->Shield = Unit.shield;
			Shown->bStanding = Unit.standing;
			Shown->bOnField = Unit.standing || !Unit.spec.isConstruct;
			Shown->bSneaking = Unit.hidden;
			Shown->bCarriesShield = Unit.standing && Unit.carriedShieldHealth > 0.0;
			Shown->Lunge = {};
		}
	}
}

void FDelvePlayback::Play(const delve::CombatState& State, const delve::CombatEvents& Events)
{
	LearnActionNames(State);
	if (!IsBusy())
	{
		Queue.Reset();
		Next = 0;
		bBegun = false;
	}
	for (const CombatEvent& Event : Events)
	{
		Queue.Add(Event);
	}
}

const FDelveShownUnit* FDelvePlayback::Find(int32 UnitId) const
{
	return Units.FindByPredicate([UnitId](const FDelveShownUnit& Unit) { return Unit.Id == UnitId; });
}

FDelveShownUnit* FDelvePlayback::FindMutable(int32 UnitId)
{
	return Units.FindByPredicate([UnitId](const FDelveShownUnit& Unit) { return Unit.Id == UnitId; });
}

FString FDelvePlayback::NameOf(int32 UnitId) const
{
	const FDelveShownUnit* Unit = Find(UnitId);
	return Unit != nullptr ? Unit->Name : FString(TEXT("Cover"));
}

void FDelvePlayback::AddText(int32 UnitId, const FString& Text, const FLinearColor& Color)
{
	const FDelveShownUnit* Unit = Find(UnitId);
	if (Unit == nullptr)
	{
		return;
	}
	// Stack texts that appear on the same unit at the same time.
	int32 Recent = 0;
	for (const FDelveFloatingText& Other : Texts)
	{
		Recent += Other.Age < 0.25 && delve::Length(Other.At - Unit->Feet) < 2.8 ? 1 : 0;
	}
	Texts.Add({Unit->Feet + delve::Vec3{0.0, 0.0, 2.0 + 0.25 * Recent}, Text, Color});
}

void FDelvePlayback::AddLog(const FString& Line)
{
	Log.Add(Line);
	if (Log.Num() > LogLines)
	{
		Log.RemoveAt(0, Log.Num() - LogLines);
	}
}

void FDelvePlayback::Tick(double DeltaSeconds)
{
	const double Step = DeltaSeconds * Speed;
	for (FDelveTracer& Tracer : Tracers)
	{
		Tracer.Age += Step;
	}
	Tracers.RemoveAll([](const FDelveTracer& Tracer) { return Tracer.Age > Tracer.FlightTime + TracerFade; });
	for (FDelveBlast& Blast : Blasts)
	{
		Blast.Age += Step;
	}
	Blasts.RemoveAll([](const FDelveBlast& Blast) { return Blast.Age > BlastFade; });
	for (FDelveFloatingText& Text : Texts)
	{
		Text.Age += DeltaSeconds;
	}
	Texts.RemoveAll([](const FDelveFloatingText& Text) { return Text.Age > TextFade; });
	for (FDelveShownUnit& Unit : Units)
	{
		Unit.HitFlash = FMath::Max(0.0, Unit.HitFlash - Step * 3.0);
	}

	double Left = Step;
	while (IsBusy())
	{
		const CombatEvent& Event = Queue[Next];
		if (!bBegun)
		{
			bBegun = true;
			Elapsed = 0.0;
			Duration = 0.0;
			Begin(Event);
		}
		const double Used = FMath::Min(Left, Duration - Elapsed);
		Elapsed += Used;
		Left -= Used;
		Advance(Event, Duration > 0.0 ? Elapsed / Duration : 1.0);
		if (Elapsed + 1e-9 < Duration)
		{
			return;
		}
		++Next;
		bBegun = false;
	}
}

void FDelvePlayback::Begin(const CombatEvent& Event)
{
	FDelveShownUnit* Source = FindMutable(Event.sourceId);
	FDelveShownUnit* Target = FindMutable(Event.targetId);
	const FString SourceName = NameOf(Event.sourceId);
	const FString TargetName = NameOf(Event.targetId);

	switch (Event.type)
	{
	case CombatEventType::RoundStarted:
		AddLog(TEXT("---"));
		break;
	case CombatEventType::TurnStarted:
		Duration = 0.3;
		break;
	case CombatEventType::ActionUsed:
	{
		const TArray<FString>* Names = ActionNames.Find(Event.sourceId);
		const int32 Index = static_cast<int32>(Event.amount);
		if (Names != nullptr && Names->IsValidIndex(Index))
		{
			AddLog(FString::Printf(TEXT("%s: %s"), *SourceName, *(*Names)[Index]));
			AddText(Event.sourceId, (*Names)[Index], FLinearColor::White);
		}
		// Many small shots should take about as long as one.
		VolleySize = 0;
		for (int32 Index2 = Next + 1; Index2 < Queue.Num() && Queue[Index2].type != CombatEventType::ActionUsed; ++Index2)
		{
			VolleySize += Queue[Index2].type == CombatEventType::ShotFired ? 1 : 0;
		}
		Duration = 0.2;
		break;
	}
	case CombatEventType::CardDrawn:
	{
		const TArray<FString>* Names = ActionNames.Find(Event.targetId);
		const int32 Index = static_cast<int32>(Event.amount);
		if (Names != nullptr && Names->IsValidIndex(Index))
		{
			AddLog(FString::Printf(TEXT("   %s draws %s"), *TargetName, *(*Names)[Index]));
			AddText(Event.targetId, TEXT("Draws ") + (*Names)[Index], StatusColor);
		}
		Duration = 0.25;
		break;
	}
	case CombatEventType::Moved:
		Duration = Event.amount / WalkSpeed;
		break;
	case CombatEventType::ShotFired:
		bShotInFlight = true;
		break;
	case CombatEventType::CreatureHit:
	case CombatEventType::ObstacleHit:
	case CombatEventType::ShotMissed:
		if (bShotInFlight)
		{
			const double Flight = FMath::Clamp(delve::Length(Event.to - Event.from) / BulletSpeed, 0.05, 0.35);
			Duration = Flight / FMath::Max(1.0, VolleySize * 0.6);
			Tracers.Add({Event.from, Event.to, 0.0, Duration, Source == nullptr || Source->Team == delve::kPartyTeam});
			bShotInFlight = false;
		}
		else if (Event.type == CombatEventType::CreatureHit)
		{
			Duration = 0.22;
		}
		break;
	case CombatEventType::Pushed:
		Duration = 0.2;
		break;
	case CombatEventType::Damaged:
		if (Target != nullptr)
		{
			Target->Health = FMath::Max(0.0, Target->Health - Event.amount);
			Target->HitFlash = 1.0;
			if (Event.amount > 0.0)
			{
				AddText(Event.targetId, TEXT("-") + Rounded(Event.amount), DamageColor);
				AddLog(FString::Printf(TEXT("   %s loses %s"), *TargetName, *Rounded(Event.amount)));
			}
			else
			{
				AddText(Event.targetId, TEXT("Absorbed"), ShieldColor);
			}
		}
		break;
	case CombatEventType::Reacted:
		AddText(Event.sourceId, Event.amount > 0.0 ? TEXT("Reaction -") + Rounded(Event.amount) : FString(TEXT("Opportunity!")), ShieldColor);
		break;
	case CombatEventType::Shielded:
		if (Target != nullptr)
		{
			Target->Shield = FMath::Max(Target->Shield, Event.amount);
		}
		AddText(Event.targetId, FString::Printf(TEXT("+%s shield"), *Rounded(Event.amount)), ShieldColor);
		break;
	case CombatEventType::Healed:
		if (Target != nullptr)
		{
			Target->Health = FMath::Min(Target->MaxHealth, Target->Health + Event.amount);
		}
		AddText(Event.targetId, TEXT("+") + Rounded(Event.amount), HealColor);
		break;
	case CombatEventType::Downed:
	case CombatEventType::Died:
		if (Target != nullptr)
		{
			Target->bStanding = false;
			Target->bCarriesShield = false;
		}
		AddText(Event.targetId, TEXT("Down"), DamageColor);
		AddLog(FString::Printf(TEXT("   %s goes down"), *TargetName));
		Duration = 0.35;
		break;
	case CombatEventType::HelpedUp:
		if (Target != nullptr)
		{
			Target->bStanding = true;
			Target->Health = Event.amount;
		}
		AddText(Event.targetId, TEXT("Back up"), HealColor);
		Duration = 0.3;
		break;
	case CombatEventType::Turned:
		if (Target != nullptr)
		{
			Target->FacingDegrees = Event.amount;
		}
		break;
	case CombatEventType::Summoned:
		if (Target != nullptr)
		{
			Target->Feet = Event.to;
			Target->bOnField = true;
			Target->bStanding = true;
			Target->Health = Target->MaxHealth;
		}
		Duration = 0.2;
		break;
	case CombatEventType::Hidden:
	case CombatEventType::Revealed:
		if (Target != nullptr)
		{
			Target->bSneaking = Event.type == CombatEventType::Hidden;
		}
		AddText(Event.targetId, Event.type == CombatEventType::Hidden ? TEXT("Hidden") : TEXT("Revealed"), StatusColor);
		break;
	case CombatEventType::CarriedShieldHit:
		AddText(Event.targetId, TEXT("Shield -") + Rounded(Event.amount), ShieldColor);
		break;
	case CombatEventType::CarriedShieldBroken:
		if (Target != nullptr)
		{
			Target->bCarriesShield = false;
		}
		AddText(Event.targetId, TEXT("Shield broken"), DamageColor);
		break;
	case CombatEventType::Exploded:
		Blasts.Add({Event.to, Event.amount});
		Duration = 0.25;
		break;
	case CombatEventType::Marked: AddText(Event.targetId, TEXT("Marked"), StatusColor); break;
	case CombatEventType::Analyzed: AddText(Event.targetId, TEXT("Analyzed"), StatusColor); break;
	case CombatEventType::Challenged: AddText(Event.targetId, TEXT("Challenged"), StatusColor); break;
	case CombatEventType::Hindered: AddText(Event.targetId, TEXT("Hindered"), StatusColor); break;
	case CombatEventType::Empowered: AddText(Event.targetId, TEXT("Empowered"), StatusColor); break;
	default:
		break;
	}
}

void FDelvePlayback::Advance(const CombatEvent& Event, double Share)
{
	if (Event.type == CombatEventType::Moved)
	{
		FDelveShownUnit* Mover = FindMutable(Event.sourceId);
		if (Mover == nullptr || Event.points.empty())
		{
			return;
		}
		double Remaining = Event.amount * Share;
		Mover->Feet = Event.points.back();
		for (size_t Index = 0; Index + 1 < Event.points.size(); ++Index)
		{
			const delve::Vec3 Leg = Event.points[Index + 1] - Event.points[Index];
			const double Length = delve::Length(Leg);
			if (Remaining < Length)
			{
				Mover->Feet = Event.points[Index] + Leg * (Remaining / Length);
				Mover->FacingDegrees = delve::FacingToward(Event.points[Index], Event.points[Index + 1]);
				break;
			}
			Remaining -= Length;
		}
	}
	else if (Event.type == CombatEventType::Pushed)
	{
		if (FDelveShownUnit* Pushed = FindMutable(Event.targetId))
		{
			Pushed->Feet = Event.from + (Event.to - Event.from) * Share;
		}
	}
	else if (Event.type == CombatEventType::CreatureHit && Duration > 0.2)
	{
		// A melee swing: step in and back again.
		FDelveShownUnit* Attacker = FindMutable(Event.sourceId);
		if (Attacker != nullptr && delve::Length(Event.to - Event.from) < 4.0)
		{
			const delve::Vec3 Toward = delve::NormalizeOr({Event.to.x - Event.from.x, Event.to.y - Event.from.y, 0.0}, {});
			Attacker->Lunge = Share < 1.0 ? Toward * (LungeDistance * FMath::Sin(Share * PI)) : delve::Vec3{};
		}
	}
}
