#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "DelveCore/AimPreview.h"
#include "DelveCore/AimTuning.h"
#include "DelveCore/CollisionWorld.h"
#include "DelveCore/RandomStream.h"
#include "DelveCore/Shot.h"

#include "DelveShotTest.generated.h"

class UTextRenderComponent;

UENUM()
enum class EDelveTestCover : uint8
{
	None,
	HalfWall,
	Corner
};

/**
 * The first shot. Drop one into a level, change its settings in the Details panel, and press Fire.
 * It draws the rules shapes, the aim cone and every shot. Works in the editor without pressing Play.
 */
UCLASS()
class DELVE_API ADelveShotTest : public AActor
{
	GENERATED_BODY()

public:
	ADelveShotTest();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual bool ShouldTickIfViewportsOnly() const override { return true; }

	UFUNCTION(CallInEditor, Category = "Delve")
	void Fire();

	UFUNCTION(CallInEditor, Category = "Delve")
	void Fire20();

	UFUNCTION(CallInEditor, Category = "Delve")
	void ClearShots();

	/** Meters from the shooter to the enemy. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = 2, ClampMax = 35))
	double EnemyDistance = 10.0;

	UPROPERTY(EditAnywhere, Category = "Delve")
	EDelveTestCover Cover = EDelveTestCover::HalfWall;

	/** Puts an ally close to the line of fire. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	bool bAllyNearLineOfFire = false;

	/** Higher Perception narrows the aim cone. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = 1, ClampMax = 20))
	int32 Perception = 10;

	/** The same seed always gives the same series of shots. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	int32 Seed = 1;

private:
	struct FShotPlayback
	{
		FVector From;
		FVector To;
		double Age = 0.0;
		FColor Color;
	};

	void Rebuild();
	void FireShots(int32 Count);
	void DrawRoom() const;
	void DrawShots(double DeltaSeconds);
	void UpdateText();
	FVector ToWorld(const delve::Vec3& Meters) const;

	UPROPERTY()
	TObjectPtr<UTextRenderComponent> ResultText;

	delve::AimTuning Tuning;
	delve::CollisionWorld Room;
	delve::ShotSpec Shot;
	delve::Vec3 AimPoint;
	TOptional<delve::AimPreview> Preview;
	TOptional<delve::RandomStream> CombatRandom;
	TArray<FShotPlayback> Shots;
	FString LoadError;
	int32 ShotCount = 0;
	int32 EnemyHits = 0;
	int32 AllyHits = 0;
};
