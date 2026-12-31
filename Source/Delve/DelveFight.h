#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"

#include "DelveCore/CardGenerator.h"
#include "DelveCore/Cards.h"
#include "DelveCore/Combat.h"
#include "DelveCore/DelveRun.h"
#include "DelveCore/PlayerTurn.h"
#include "DelveCore/RandomStream.h"
#include "DelveCore/Units.h"
#include "DelveCore/WalkMap.h"
#include "DelvePlayback.h"

#include "DelveFight.generated.h"

class ACameraActor;
class ADelveFightHud;
class APlayerController;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;

/** The simple shapes that stand in for one unit. */
USTRUCT()
struct FDelveUnitShapes
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<USceneComponent> Root;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Head;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Nose;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Shield;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Base;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> BodyMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> BaseMaterial;
};

enum class EDelveFightPhase : uint8
{
	Broken,  // the data couldn't be loaded; see GetProblem
	Playing, // showing what just happened
	Player,  // waiting for the player
	Over
};

/** What the player is pointing at, and what would happen on a click. */
struct FDelveHover
{
	int32 UnitId = delve::kNoCreature;
	bool bOnFloor = false;
	delve::Vec3 Floor;
	FString Reason; // why a click wouldn't work; empty when it would
	bool bCanClick = false;
	delve::ActionTarget Target;
	double MoveMeters = 0.0;
	FString Warning; // allowed, but with a catch
	TArray<delve::Vec3> Path;
};

/** Real time spent on one round. */
struct FDelveRoundTime
{
	int32 Round = 0;
	double PlayerSeconds = 0.0;
	double PlaybackSeconds = 0.0;
	int32 PlayerTurns = 0;

	double Total() const { return PlayerSeconds + PlaybackSeconds; }
};

/**
 * A whole run of fights against the AI. Place one in any level and press Play: it takes over the camera and the mouse.
 * Wounds and spent cards carry over from fight to fight until the next restoration.
 * The rules live in DelveCore. This actor only asks them questions, passes on the player's choices and shows the result.
 */
UCLASS()
class DELVE_API ADelveFight : public AActor
{
	GENERATED_BODY()

public:
	ADelveFight();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaSeconds) override;

	/** Unit names from Data/units.json. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	TArray<FString> Party;

	/** A group from Data/units.json: Raiders, Guards, Machines, Beasts or Undead. Leave empty for a random one each fight. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	FString EnemyGroup;

	/** Starter decks from Data/cards.json, for the subclasses that have one. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	bool bUseCards = true;

	/** After every win, choose one of three generated cards. It replaces the weakest card in the deck of whoever can use it. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (EditCondition = "bUseCards"))
	bool bFindCards = true;

	/** Wins between restorations of health and cards. 0 for never. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "0"))
	int32 RestoreEvery = 10;

	/** Wins after which spent found cards come back. 0 waits for the restoration, like all other cards. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "0", EditCondition = "bUseCards && bFindCards"))
	int32 FoundCardsBackEvery = 0;

	/** How much stronger the enemies get after every win. 0.05 is 5%. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "0", ClampMax = "1"))
	float GrowthPerFight = 0.05f;

	/** Decides the rooms, the cards and every roll. The same seed and the same choices give the same run. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "0"))
	int32 Seed = 1;

	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "0.25", ClampMax = "4"))
	float PlaybackSpeed = 1.0f;

	/** Makes the picture brighter or darker. Each step of 1 doubles or halves the light. */
	UPROPERTY(EditAnywhere, Category = "Delve", meta = (ClampMin = "-6", ClampMax = "6"))
	float Brightness = 1.0f;

	/** Lights the room from straight above and switches off the level's own directional lights while playing. */
	UPROPERTY(EditAnywhere, Category = "Delve")
	bool bOwnLight = true;

	// For the interface.
	EDelveFightPhase GetPhase() const { return Phase; }
	const FString& GetProblem() const { return Problem; }
	const delve::CombatState& GetState() const { return State; }
	const FString& GetEnemyName() const { return EnemyName; }
	int32 GetFightNumber() const { return FightNumber; }
	int32 GetFightsUntilRestored() const { return delve::FightsUntilRestored(Run); }
	bool WasRestored() const { return bRestored; }
	bool WasWon() const { return bWon; }
	int32 GetPartyLevel() const { return delve::LevelAfter(Run.fightsWon); }

	/** The found cards to choose from after a win, and which one was taken. */
	const TArray<delve::CardOffer>& GetOffers() const { return Offers; }
	int32 GetTakenOffer() const { return TakenOffer; }
	TArray<FString> DescribeOffer(int32 Index) const;
	void TakeOffer(int32 Index);

	/** Indexes of the actions the player can see: the kit first, then the cards still in hand. */
	TArray<int32> GetVisibleActions(const delve::Unit& Unit) const;
	const FDelvePlayback& GetPlayback() const { return Playback; }
	const delve::Unit* GetPlayerUnit() const;
	const delve::ActionSpec* GetSelectedAction() const;
	int32 GetSelectedIndex() const { return SelectedAction; }
	const FDelveHover& GetHover() const { return Hover; }
	const delve::ActionForecast* GetForecast() const { return Forecast.IsSet() ? &Forecast.GetValue() : nullptr; }
	const TArray<FDelveRoundTime>& GetRoundTimes() const { return RoundTimes; }
	bool IsTurning() const { return bTurning; }
	FVector ToWorld(const delve::Vec3& Meters) const;
	FLinearColor ColorOf(int32 UnitId) const;

	void SelectAction(int32 ActionIndex);
	void EndPlayerTurn();

private:
	void NewRun();
	void NextFight();
	void ResetView();
	bool LoadData();
	bool PickUnits(const TArray<FString>& Names, std::vector<delve::UnitSpec>& Out);
	void Fail(const FString& Message);
	void SpawnCamera();
	void TakeOverPlayer(APlayerController& Player);
	void HoldView(APlayerController& Player);

	void ContinueFight();
	void BeginPlayerTurn();
	void AfterPlayerChoice(const delve::CombatEvents& Events);
	void FinishFight();
	void SaveRoundTimes(const TCHAR* Result);
	void AppendToFile(const TCHAR* Name, const TCHAR* Header, const FString& Lines) const;
	void SyncShown();

	void HandleKeys(ADelveFightHud* Hud);
	void HandleMouse(ADelveFightHud* Hud);
	void UseSelectedAction();
	void UpdateHover(const ADelveFightHud* Hud);
	void UpdateMoveHover(const delve::Unit& Unit);
	void UpdateActionHover(const delve::Unit& Unit);
	void UpdateForecast();
	double FacingAtEndOfMove(const delve::Unit& Unit, const delve::Vec3& Destination) const;
	bool FindPointer(FVector& OutOrigin, FVector& OutDirection) const;

	void UpdateCamera(float DeltaSeconds);

	void BuildRoom();
	void BuildUnits();
	void LightRoom();
	void ClearShapes();
	UStaticMeshComponent* AddShape(USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material, const FVector& Location, const FVector& Scale);
	UMaterialInstanceDynamic* MakeMaterial(const FLinearColor& Color);
	void UpdateRaisedWalls();
	void UpdateUnitShapes();

	void DrawGuides() const;
	void DrawEffects() const;
	void DrawMoveArea() const;
	void DrawCircle(const delve::Vec3& Center, double Radius, const FColor& Color, float Thickness = 3.0f) const;
	void DrawFacing(const delve::Vec3& Feet, double Degrees, const FColor& Color) const;
	void DrawActionGuides(const delve::Unit& Unit, const delve::ActionSpec& Action) const;

	UPROPERTY(VisibleAnywhere, Category = "Delve")
	TObjectPtr<USceneComponent> SceneRoot;

	/** Spawned for the fight. The player looks through it the whole time. */
	UPROPERTY(Transient)
	TObjectPtr<ACameraActor> ViewCamera;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CylinderMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> SphereMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> ShapeMaterial;

	/** Everything built for the current fight, so the next one can clear it away. */
	UPROPERTY()
	TArray<TObjectPtr<USceneComponent>> Shapes;

	UPROPERTY()
	TMap<int32, FDelveUnitShapes> UnitShapes;

	UPROPERTY()
	TMap<int32, TObjectPtr<UStaticMeshComponent>> RaisedWalls;

	EDelveFightPhase Phase = EDelveFightPhase::Broken;
	FString Problem;

	delve::AimTuning Aim;
	delve::UnitCatalog Catalog;
	delve::CardCatalog Cards;
	delve::CardRules CardRules;
	TArray<delve::CardOffer> Offers;
	int32 TakenOffer = INDEX_NONE;
	TArray<FString> PlayedCards; // finished lines for the file
	delve::DelveRun Run;
	TArray<FString> RunGroups;
	FString EnemyName;
	int32 FightNumber = 0;
	bool bRestored = false;
	bool bWon = false;
	delve::CombatState State;
	TOptional<delve::RandomStream> AiPreview;
	FDelvePlayback Playback;
	int32 ActiveUnit = delve::kNoCreature;
	bool bPlayerActs = false; // the active unit is the player's to control
	TArray<delve::HazardArea> ShownHazards;
	TArray<delve::SanctuaryArea> ShownSanctuaries;

	int32 SelectedAction = INDEX_NONE;
	FDelveHover Hover;
	TOptional<delve::WalkMap> Reach;
	TArray<TPair<delve::Vec3, delve::Vec3>> ReachOutline;
	TOptional<delve::ActionForecast> Forecast;
	int32 ForecastAction = INDEX_NONE;
	delve::ActionTarget ForecastTarget;
	bool bTurning = false;
	bool bPlacing = false; // the mouse is held down on a destination, to choose where to look
	delve::Vec3 Placement;

	TArray<FDelveRoundTime> RoundTimes;

	bool bTookOver = false;
	int32 ViewReports = 0;
	delve::Vec3 CameraFocus;
	TOptional<delve::Vec3> CameraGoal;
	double CameraYaw = 0.0;
	double CameraDistance = 24.0; // meters
};
