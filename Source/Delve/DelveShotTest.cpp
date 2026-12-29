#include "DelveShotTest.h"

#include "Components/SceneComponent.h"
#include "Components/TextRenderComponent.h"
#include "DrawDebugHelpers.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "DelveCore/TestRoom.h"
#include "DelveUnits.h"

#include <string>

namespace
{
	constexpr double ProjectileSpeed = 4000.0; // centimeters per second, slow enough to follow
	constexpr int32 PreviewSamplesPerFrame = 200;
	constexpr int32 PreviewSamplesTotal = 4000;
	constexpr int32 MaxShotsShown = 200;

	const FColor ShooterColor(80, 160, 255);
	const FColor AllyColor(90, 220, 120);
	const FColor EnemyColor(255, 90, 80);
	const FColor CoverColor(200, 200, 200);
	const FColor MissColor(255, 200, 60);

	delve::TestCover ToCore(EDelveTestCover Cover)
	{
		switch (Cover)
		{
		case EDelveTestCover::HalfWall: return delve::TestCover::HalfWall;
		case EDelveTestCover::Corner: return delve::TestCover::Corner;
		default: return delve::TestCover::None;
		}
	}
}

ADelveShotTest::ADelveShotTest()
{
	PrimaryActorTick.bCanEverTick = true;

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	ResultText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("ResultText"));
	ResultText->SetupAttachment(RootComponent);
	ResultText->SetHorizontalAlignment(EHTA_Center);
	ResultText->SetWorldSize(35.0f);
}

void ADelveShotTest::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Rebuild();
}

void ADelveShotTest::Rebuild()
{
	Shots.Reset();
	Preview.Reset();
	ShotCount = 0;
	EnemyHits = 0;
	AllyHits = 0;
	LoadError.Reset();
	CombatRandom.Emplace(static_cast<uint64>(Seed), delve::StreamId::Combat);

	const FString Path = FPaths::ProjectDir() / TEXT("Data/aim.json");
	FString Contents;
	if (!FFileHelper::LoadFileToString(Contents, *Path))
	{
		LoadError = FString::Printf(TEXT("Can't open %s"), *Path);
		return;
	}
	const FTCHARToUTF8 Utf8(*Contents);
	std::string Error;
	if (!delve::LoadAimTuning(std::string_view(reinterpret_cast<const char*>(Utf8.Get()), Utf8.Length()),
			"Data/aim.json", Tuning, Error))
	{
		LoadError = UTF8_TO_TCHAR(Error.c_str());
		return;
	}

	delve::TestRoomOptions Options;
	Options.distance = EnemyDistance;
	Options.cover = ToCore(Cover);
	Options.allyNearLineOfFire = bAllyNearLineOfFire;
	Room = delve::BuildTestRoom(Options);
	Shot.coneHalfAngleDegrees = delve::ConeHalfAngleFor(Tuning, Perception);

	const std::optional<delve::AimSolution> Aim =
		delve::FindAimPoint(Room, delve::kTestShooterId, delve::kTestEnemyId);
	if (!Aim)
	{
		LoadError = TEXT("The enemy is fully hidden");
		return;
	}
	AimPoint = Aim->point;
	Preview.Emplace(delve::kTestShooterId, AimPoint, Shot, static_cast<uint64>(Seed));

	ResultText->SetRelativeLocation(DelveUnits::ToUnreal({EnemyDistance, 0.0, 2.9}));
	ResultText->SetRelativeRotation(FRotator(0.0, 180.0, 0.0));
}

void ADelveShotTest::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (Preview.IsSet())
	{
		if (Preview->SampleCount() < PreviewSamplesTotal)
		{
			Preview->AddSamples(Room, PreviewSamplesPerFrame);
		}
		DrawRoom();
		DrawShots(DeltaSeconds);
	}
	UpdateText();
}

void ADelveShotTest::Fire()
{
	FireShots(1);
}

void ADelveShotTest::Fire20()
{
	FireShots(20);
}

void ADelveShotTest::ClearShots()
{
	Rebuild();
}

void ADelveShotTest::FireShots(int32 Count)
{
	if (!Preview.IsSet() || !CombatRandom.IsSet())
	{
		return;
	}
	for (int32 Index = 0; Index < Count; ++Index)
	{
		// The rules decide the whole result here. Everything after this is playback.
		const std::vector<delve::CombatEvent> Events =
			delve::ResolveShot(Room, delve::kTestShooterId, AimPoint, Shot, CombatRandom.GetValue());
		if (Events.empty())
		{
			continue;
		}
		const delve::CombatEvent& Result = Events.back();

		FShotPlayback& Playback = Shots.AddDefaulted_GetRef();
		Playback.From = ToWorld(Result.from);
		Playback.To = ToWorld(Result.to);
		Playback.Age = -0.08 * Index; // a volley leaves one shot at a time
		Playback.Color = MissColor;

		++ShotCount;
		if (Result.type == delve::CombatEventType::CreatureHit)
		{
			const bool bEnemy = Result.targetId == delve::kTestEnemyId;
			EnemyHits += bEnemy ? 1 : 0;
			AllyHits += bEnemy ? 0 : 1;
			Playback.Color = bEnemy ? EnemyColor : AllyColor;
		}
	}
	if (Shots.Num() > MaxShotsShown)
	{
		Shots.RemoveAt(0, Shots.Num() - MaxShotsShown);
	}
}

void ADelveShotTest::DrawRoom() const
{
	const UWorld* World = GetWorld();
	const FQuat Rotation = GetActorQuat();

	for (const delve::Creature& Creature : Room.creatures)
	{
		const FColor Color = Creature.id == delve::kTestShooterId ? ShooterColor
			: Creature.id == delve::kTestEnemyId				  ? EnemyColor
																  : AllyColor;
		const delve::Vec3 Middle = Creature.feet + delve::Vec3{0.0, 0.0, Creature.height * 0.5};
		DrawDebugCapsule(World, ToWorld(Middle), static_cast<float>(Creature.height * 50.0),
			static_cast<float>(Creature.radius * 100.0), Rotation, Color, false, -1.0f, 0, 2.0f);
	}
	for (const delve::Obstacle& Obstacle : Room.obstacles)
	{
		DrawDebugBox(World, ToWorld(Obstacle.center), DelveUnits::ToUnreal(Obstacle.halfSize),
			Rotation * FQuat(FRotator(0.0, Obstacle.yawDegrees, 0.0)), CoverColor, false, -1.0f, 0, 2.0f);
	}

	const delve::Creature* Shooter = delve::FindCreature(Room, delve::kTestShooterId);
	if (Shooter != nullptr)
	{
		const FVector Muzzle = ToWorld(delve::MuzzlePosition(*Shooter));
		const FVector Target = ToWorld(AimPoint);
		const float HalfAngle = static_cast<float>(FMath::DegreesToRadians(Shot.coneHalfAngleDegrees));
		DrawDebugCone(World, Muzzle, (Target - Muzzle).GetSafeNormal(), static_cast<float>(FVector::Dist(Muzzle, Target)),
			HalfAngle, HalfAngle, 24, ShooterColor, false, -1.0f, 0, 0.5f);
	}
}

void ADelveShotTest::DrawShots(double DeltaSeconds)
{
	const UWorld* World = GetWorld();
	for (FShotPlayback& Playback : Shots)
	{
		Playback.Age += DeltaSeconds;
		if (Playback.Age < 0.0)
		{
			continue;
		}
		const double Length = FVector::Dist(Playback.From, Playback.To);
		const double Travelled = FMath::Min(Length, Playback.Age * ProjectileSpeed);
		const FVector Head = Playback.From + (Playback.To - Playback.From).GetSafeNormal() * Travelled;
		DrawDebugLine(World, Playback.From, Head, Playback.Color, false, -1.0f, 0, 0.5f);
		DrawDebugSphere(World, Head, 5.0f, 8, Playback.Color, false, -1.0f, 0, 1.0f);
	}
}

void ADelveShotTest::UpdateText()
{
	if (!Preview.IsSet())
	{
		ResultText->SetText(FText::FromString(LoadError));
		return;
	}

	FString Text = FString::Printf(TEXT("Hit chance %.0f%%"), 100.0 * Preview->HitChance(delve::kTestEnemyId));
	if (bAllyNearLineOfFire)
	{
		Text += FString::Printf(TEXT("<br>Ally at risk %.0f%%"), 100.0 * Preview->HitChance(delve::kTestAllyId));
	}
	if (ShotCount > 0)
	{
		Text += FString::Printf(TEXT("<br>%d of %d hit"), EnemyHits, ShotCount);
		if (AllyHits > 0)
		{
			Text += FString::Printf(TEXT(", %d hit the ally"), AllyHits);
		}
	}
	ResultText->SetText(FText::FromString(Text));
}

FVector ADelveShotTest::ToWorld(const delve::Vec3& Meters) const
{
	return GetActorTransform().TransformPosition(DelveUnits::ToUnreal(Meters));
}
