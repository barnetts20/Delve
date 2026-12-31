#include "DelveFight.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/DirectionalLight.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/ConstructorHelpers.h"
#include "Widgets/SViewport.h"

#include "DelveCore/AutoFight.h"
#include "DelveCore/CombatAi.h"
#include "DelveData.h"
#include "DelveFightHud.h"
#include "DelveUnits.h"

DEFINE_LOG_CATEGORY_STATIC(LogDelveFight, Log, All);

namespace
{
	constexpr double FloorLift = 10.0; // centimeters, so the room doesn't flicker against a floor already in the level
	constexpr double GuideHeight = 0.04; // meters above the floor for lines drawn on it
	constexpr double CameraPitch = 52.0;
	constexpr double CameraFieldOfView = 55.0;
	constexpr double CurbHeight = 0.25; // the outer walls are drawn this low, so they never hide anyone
	constexpr double SmallestLookDrag = 0.6; // meters the mouse has to travel before a drag chooses a facing
	constexpr double FastForward = 4.0;
	constexpr int32 ForecastSamples = 300;
	constexpr double ForecastSecondsPerFrame = 0.003;

	const FColor MoveColor(110, 190, 255);
	const FColor PathColor(255, 255, 255);
	const FColor RangeColor(255, 215, 110);
	const FColor AreaColor(255, 140, 60);
	const FColor BlockedColor(150, 150, 150);
	const FColor PartyShotColor(140, 220, 255);
	const FColor EnemyShotColor(255, 130, 90);

	const FLinearColor PartyTeamColor(0.05f, 0.25f, 0.8f);
	const FLinearColor EnemyTeamColor(0.7f, 0.06f, 0.04f);

	const FLinearColor PartyColors[] = {
		FLinearColor(0.10f, 0.40f, 0.95f),
		FLinearColor(0.10f, 0.75f, 0.45f),
		FLinearColor(0.60f, 0.30f, 0.95f),
		FLinearColor(0.95f, 0.85f, 0.35f),
		FLinearColor(0.20f, 0.85f, 0.90f),
	};
	const FLinearColor EnemyColors[] = {
		FLinearColor(0.85f, 0.16f, 0.10f),
		FLinearColor(0.95f, 0.45f, 0.12f),
		FLinearColor(0.75f, 0.15f, 0.40f),
	};

	delve::Vec3 Along(double Degrees)
	{
		const double Radians = delve::DegreesToRadians(Degrees);
		return {FMath::Cos(Radians), FMath::Sin(Radians), 0.0};
	}

	bool IsSameTarget(const delve::ActionTarget& A, const delve::ActionTarget& B)
	{
		return A.unitId == B.unitId && delve::Length(A.point - B.point) < 0.1;
	}
}

ADelveFight::ADelveFight()
{
	PrimaryActorTick.bCanEverTick = true;
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false; // a large streamed level must not unload the fight
#endif

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = SceneRoot;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = Cube.Object;
	CylinderMesh = Cylinder.Object;
	SphereMesh = Sphere.Object;
	ShapeMaterial = Material.Object;

	Party = {TEXT("defender"), TEXT("specialist"), TEXT("elementalist"), TEXT("doctor")};
}

void ADelveFight::BeginPlay()
{
	Super::BeginPlay();
	SpawnCamera();
	if (bOwnLight)
	{
		LightRoom();
	}
	NewRun();
	UpdateCamera(0.0f);
}

void ADelveFight::EndPlay(const EEndPlayReason::Type Reason)
{
	if (Phase == EDelveFightPhase::Playing || Phase == EDelveFightPhase::Player)
	{
		SaveRoundTimes(TEXT("left"));
	}
	Super::EndPlay(Reason);
}

// Setting up a fight

void ADelveFight::Fail(const FString& Message)
{
	Phase = EDelveFightPhase::Broken;
	Problem = Message;
	UE_LOG(LogDelveFight, Error, TEXT("%s"), *Message);
}

bool ADelveFight::LoadData()
{
	std::string Text;
	std::string Error;
	FString FileError;
	if (!DelveData::LoadText(TEXT("Data/aim.json"), Text, FileError))
	{
		Fail(FileError);
		return false;
	}
	if (!delve::LoadAimTuning(Text, "Data/aim.json", Aim, Error))
	{
		Fail(DelveData::ToString(Error));
		return false;
	}
	if (!DelveData::LoadText(TEXT("Data/units.json"), Text, FileError))
	{
		Fail(FileError);
		return false;
	}
	delve::UnitCatalog Loaded;
	if (!delve::LoadUnitCatalog(Text, "Data/units.json", Loaded, Error))
	{
		Fail(DelveData::ToString(Error));
		return false;
	}
	Catalog = MoveTemp(Loaded);
	if (!DelveData::LoadText(TEXT("Data/cards.json"), Text, FileError))
	{
		Fail(FileError);
		return false;
	}
	if (!delve::LoadCards(Text, "Data/cards.json", Catalog, Cards, Error))
	{
		Fail(DelveData::ToString(Error));
		return false;
	}
	if (!DelveData::LoadText(TEXT("Data/card-generator.json"), Text, FileError))
	{
		Fail(FileError);
		return false;
	}
	if (!delve::LoadCardRules(Text, "Data/card-generator.json", Catalog, CardRules, Error))
	{
		Fail(DelveData::ToString(Error));
		return false;
	}
	return true;
}

bool ADelveFight::PickUnits(const TArray<FString>& Names, std::vector<delve::UnitSpec>& Out)
{
	for (const FString& Name : Names)
	{
		const delve::UnitSpec* Spec = Catalog.Find(DelveData::ToStd(Name));
		if (Spec == nullptr)
		{
			Fail(FString::Printf(TEXT("Data/units.json has no unit called \"%s\""), *Name));
			return false;
		}
		Out.push_back(*Spec);
	}
	return true;
}

void ADelveFight::ResetView()
{
	ClearShapes();
	RoundTimes.Reset();
	ShownHazards.Reset();
	ShownSanctuaries.Reset();
	Reach.Reset();
	ReachOutline.Reset();
	Forecast.Reset();
	Hover = {};
	SelectedAction = INDEX_NONE;
	bPlacing = false;
	bPlayerActs = false;
	bRestored = false;
	bWon = false;
	Offers.Reset();
	TakenOffer = INDEX_NONE;
	ActiveUnit = delve::kNoCreature;
}

void ADelveFight::NewRun()
{
	ResetView();
	Problem.Reset();
	FightNumber = 0;

	// Loaded again for every run, so changed numbers count from the next one.
	if (!LoadData())
	{
		return;
	}
	if (Party.IsEmpty())
	{
		Fail(TEXT("The party is empty"));
		return;
	}
	std::vector<delve::UnitSpec> Members;
	if (!PickUnits(Party, Members))
	{
		return;
	}
	for (delve::UnitSpec& Member : Members)
	{
		if (bUseCards)
		{
			delve::GiveStarterDeck(Member, Cards);
		}
	}

	delve::DelveSettings Settings;
	Settings.restoreEvery = RestoreEvery;
	Settings.foundCardsBackEvery = FoundCardsBackEvery;
	Settings.growthPerFight = GrowthPerFight;
	Settings.foundCards = bFindCards ? &CardRules : nullptr;
	Settings.units = &Catalog;
	RunGroups.Reset();
	TArray<FString> GroupNames;
	for (const delve::EnemyGroup& Group : Catalog.enemyGroups)
	{
		const FString Name = DelveData::ToString(Group.name);
		GroupNames.Add(Name);
		if (!EnemyGroup.IsEmpty() && !Name.Equals(EnemyGroup, ESearchCase::IgnoreCase))
		{
			continue;
		}
		TArray<FString> UnitNames;
		for (const std::string& Unit : Group.units)
		{
			UnitNames.Add(DelveData::ToString(Unit));
		}
		if (!PickUnits(UnitNames, Settings.enemyGroups.emplace_back()))
		{
			return;
		}
		RunGroups.Add(Name);
	}
	if (RunGroups.IsEmpty())
	{
		Fail(FString::Printf(TEXT("No enemy group called \"%s\". There is %s."), *EnemyGroup, *FString::Join(GroupNames, TEXT(", "))));
		return;
	}
	Run = delve::StartRun(Members, Settings, Aim, static_cast<uint64>(FMath::Max(0, Seed)));
	NextFight();
}

void ADelveFight::NextFight()
{
	ResetView();
	delve::RunFight Fight = delve::NextFight(Run);
	State = MoveTemp(Fight.state);
	EnemyName = RunGroups[static_cast<int32>(Fight.enemyGroup)];
	++FightNumber;
	AiPreview.Emplace(Fight.seed, delve::StreamId::Preview);
	Playback.Reset(State);
	BuildRoom();
	BuildUnits();

	CameraFocus = {State.bounds.minX + 7.0, (State.bounds.minY + State.bounds.maxY) * 0.5, 0.0};
	CameraGoal.Reset();
	CameraYaw = 0.0;
	Phase = EDelveFightPhase::Playing;
	UE_LOG(LogDelveFight, Log, TEXT("Fight %d against %s, seed %d"), FightNumber, *EnemyName, Seed);
}

// The course of a fight

void ADelveFight::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (Player != nullptr)
	{
		HoldView(*Player);
	}
	ADelveFightHud* Hud = Player != nullptr ? Cast<ADelveFightHud>(Player->GetHUD()) : nullptr;
	if (Hud != nullptr)
	{
		Hud->SetFight(this);
	}

	if (!RoundTimes.IsEmpty())
	{
		RoundTimes.Last().PlayerSeconds += Phase == EDelveFightPhase::Player ? DeltaSeconds : 0.0;
		RoundTimes.Last().PlaybackSeconds += Phase == EDelveFightPhase::Playing ? DeltaSeconds : 0.0;
	}

	const bool bFast = Player != nullptr && Player->IsInputKeyDown(EKeys::SpaceBar);
	Playback.Speed = PlaybackSpeed * (bFast ? FastForward : 1.0);
	Playback.Tick(DeltaSeconds);
	if (Phase == EDelveFightPhase::Playing && !Playback.IsBusy())
	{
		SyncShown();
		ContinueFight();
	}

	if (Player != nullptr)
	{
		UpdateHover(Hud);
		HandleKeys(Hud);
		HandleMouse(Hud);
		UpdateForecast();
	}
	UpdateCamera(DeltaSeconds);
	UpdateUnitShapes();
	if (Phase != EDelveFightPhase::Broken)
	{
		DrawGuides();
		DrawEffects();
	}
}

void ADelveFight::SyncShown()
{
	Playback.SyncTo(State);
	UpdateRaisedWalls();
	ShownHazards.Reset();
	for (const delve::HazardArea& Hazard : State.hazards)
	{
		ShownHazards.Add(Hazard);
	}
	ShownSanctuaries.Reset();
	for (const delve::SanctuaryArea& Area : State.sanctuaries)
	{
		ShownSanctuaries.Add(Area);
	}
}

void ADelveFight::ContinueFight()
{
	if (delve::WinningTeam(State) != delve::kNoTeam)
	{
		FinishFight();
		return;
	}
	const delve::Unit* Active = delve::FindUnit(State, ActiveUnit);
	if (bPlayerActs && Active != nullptr && Active->standing)
	{
		BeginPlayerTurn();
		return;
	}

	delve::CombatEvents Events;
	ActiveUnit = delve::StartNextTurn(State, Events);
	Active = delve::FindUnit(State, ActiveUnit);
	if (RoundTimes.IsEmpty() || RoundTimes.Last().Round != State.round)
	{
		RoundTimes.AddDefaulted_GetRef().Round = State.round;
	}
	bPlayerActs = Active != nullptr && Active->team == delve::kPartyTeam && !Active->spec.isConstruct;
	if (bPlayerActs)
	{
		++RoundTimes.Last().PlayerTurns;
		SelectedAction = INDEX_NONE;
		CameraGoal = Active->body.feet;
	}
	else if (Active != nullptr)
	{
		delve::TakeAiTurn(State, ActiveUnit, AiPreview.GetValue(), Events);
	}
	Playback.Play(State, Events);
}

/** Also runs after every action, since each one can change where the unit can go. */
void ADelveFight::BeginPlayerTurn()
{
	Phase = EDelveFightPhase::Player;
	const delve::Unit* Unit = delve::FindUnit(State, ActiveUnit);
	Reach.Emplace(State.world, State.bounds, ActiveUnit, Unit->movementLeft);

	// The edge of everywhere it can walk: every side of a reachable cell that has no reachable neighbor.
	constexpr double Cell = delve::WalkMap::kCellSize;
	ReachOutline.Reset();
	TSet<FIntPoint> Cells;
	for (const delve::Vec3& Spot : Reach->ReachableSpots(Cell))
	{
		Cells.Add(FIntPoint(FMath::FloorToInt32(Spot.x / Cell), FMath::FloorToInt32(Spot.y / Cell)));
	}
	const double Height = Unit->body.feet.z + GuideHeight;
	for (const FIntPoint& Point : Cells)
	{
		const double Left = Point.X * Cell;
		const double Top = Point.Y * Cell;
		const auto AddSide = [&](int32 StepX, int32 StepY, const delve::Vec3& From, const delve::Vec3& To)
		{
			if (!Cells.Contains(Point + FIntPoint(StepX, StepY)))
			{
				ReachOutline.Emplace(From, To);
			}
		};
		AddSide(-1, 0, {Left, Top, Height}, {Left, Top + Cell, Height});
		AddSide(1, 0, {Left + Cell, Top, Height}, {Left + Cell, Top + Cell, Height});
		AddSide(0, -1, {Left, Top, Height}, {Left + Cell, Top, Height});
		AddSide(0, 1, {Left, Top + Cell, Height}, {Left + Cell, Top + Cell, Height});
	}

	if (SelectedAction != INDEX_NONE && !delve::WhyNotUsable(*Unit, static_cast<size_t>(SelectedAction)).empty())
	{
		SelectedAction = INDEX_NONE;
	}
}

void ADelveFight::AfterPlayerChoice(const delve::CombatEvents& Events)
{
	Phase = EDelveFightPhase::Playing;
	Forecast.Reset();
	Hover = {};
	bPlacing = false;
	Playback.Play(State, Events);
}

void ADelveFight::EndPlayerTurn()
{
	if (Phase == EDelveFightPhase::Player)
	{
		bPlayerActs = false;
		AfterPlayerChoice({});
	}
}

void ADelveFight::FinishFight()
{
	bWon = delve::WinningTeam(State) == delve::kPartyTeam;
	SaveRoundTimes(bWon ? TEXT("won") : TEXT("lost"));
	delve::CombatEvents Events;
	delve::FinishFight(Run, State, Events); // after a win, everyone gets back up
	if (bWon)
	{
		for (delve::CardOffer& Offer : delve::OfferCards(Run, 3))
		{
			Offers.Add(MoveTemp(Offer));
		}
	}
	bRestored = bWon && RestoreEvery > 0 && Run.fightsWon % RestoreEvery == 0;
	Playback.Play(State, Events);
	SelectedAction = INDEX_NONE;
	bPlayerActs = false;
	Phase = EDelveFightPhase::Over;
}

void ADelveFight::SaveRoundTimes(const TCHAR* Result)
{
	int32 CardsPlayed = 0;
	for (const delve::Unit& Unit : State.units)
	{
		CardsPlayed += static_cast<int32>(delve::SpentCards(Unit).size() - Unit.spec.spentCards.size());
	}
	FString Lines;
	for (const FDelveRoundTime& Round : RoundTimes)
	{
		Lines += FString::Printf(TEXT("%s,%d,%d,%s,%s,%s,%d,%.1f,%.1f,%d,%d\n"), *FDateTime::Now().ToString(), Seed, FightNumber, *EnemyName,
			*FString::Join(Party, TEXT(" ")), Result, Round.Round, Round.PlayerSeconds, Round.PlaybackSeconds, Round.PlayerTurns, CardsPlayed);
		UE_LOG(LogDelveFight, Log, TEXT("Round %d took %.0f s: %.0f s of choices, %.0f s of playback"), Round.Round, Round.Total(),
			Round.PlayerSeconds, Round.PlaybackSeconds);
	}
	AppendToFile(TEXT("run-rounds.csv"), TEXT("time,seed,fight,enemies,party,result,round,player seconds,playback seconds,player turns,cards played this fight\n"), Lines);
	AppendToFile(TEXT("cards-played.csv"), TEXT("seed,fight,round,unit,card,power,health taken from enemies,health lost by friends\n"), FString::Join(PlayedCards, TEXT("")));
	PlayedCards.Reset();
}

void ADelveFight::AppendToFile(const TCHAR* Name, const TCHAR* Header, const FString& Lines) const
{
	if (Lines.IsEmpty())
	{
		return;
	}
	const FString Path = FPaths::ProjectSavedDir() / TEXT("Delve") / Name;
	const FString Text = IFileManager::Get().FileExists(*Path) ? Lines : Header + Lines;
	FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
}

// Found cards

TArray<FString> ADelveFight::DescribeOffer(int32 Index) const
{
	const delve::CardOffer& Offer = Offers[Index];
	delve::UnitSpec Member = Run.party[Offer.member];
	Member.level = GetPartyLevel();
	TArray<FString> Lines;
	const FString Holder = DelveData::ToString(delve::DisplayName(Member.id));
	const FString Old = DelveData::ToString(delve::DisplayName(Member.deck->cards[Offer.slot]->id));
	Lines.Add(FString::Printf(TEXT("Power %.0f, %d action point%s"), Offer.card->power, Offer.card->cost, Offer.card->cost == 1 ? TEXT("") : TEXT("s")));
	Lines.Add(TakenOffer == Index ? FString::Printf(TEXT("Now in the deck of the %s"), *Holder) : FString::Printf(TEXT("For the %s, instead of %s"), *Holder, *Old));
	Lines.Add(DelveData::ToString(delve::DescribeAction(delve::MakeCardAction(*Offer.card, Member))));
	for (const std::string& Line : delve::DescribeCard(*Offer.card, Member))
	{
		Lines.Add(DelveData::ToString(Line));
	}
	return Lines;
}

void ADelveFight::TakeOffer(int32 Index)
{
	if (Phase != EDelveFightPhase::Over || !Offers.IsValidIndex(Index) || TakenOffer != INDEX_NONE)
	{
		return;
	}
	FString Lines;
	for (int32 Other = 0; Other < Offers.Num(); ++Other)
	{
		// One card per line, in the same form as Data/cards.json, so good finds can be copied over.
		Lines += FString::Printf(TEXT("%s\t%d\t%d\t%s\n"), Other == Index ? TEXT("taken") : TEXT("left"), Seed, FightNumber,
			*DelveData::ToString(delve::WriteCard(*Offers[Other].card)));
	}
	AppendToFile(TEXT("found-cards.txt"), TEXT("choice\tseed\tfight\tcard\n"), Lines);
	delve::TakeCard(Run, Offers[Index]);
	TakenOffer = Index;
}

// What the interface asks for

const delve::Unit* ADelveFight::GetPlayerUnit() const
{
	return bPlayerActs ? delve::FindUnit(State, ActiveUnit) : nullptr;
}

TArray<int32> ADelveFight::GetVisibleActions(const delve::Unit& Unit) const
{
	TArray<int32> Visible;
	for (int32 Index = 0; Index < static_cast<int32>(Unit.spec.actions.size()); ++Index)
	{
		const bool bPlayed = Unit.spec.actions[static_cast<size_t>(Index)].deckSlot >= 0 && Unit.usesSpent[static_cast<size_t>(Index)] > 0;
		if (!bPlayed)
		{
			Visible.Add(Index);
		}
	}
	return Visible;
}

const delve::ActionSpec* ADelveFight::GetSelectedAction() const
{
	const delve::Unit* Unit = GetPlayerUnit();
	const bool bValid = Unit != nullptr && SelectedAction >= 0 && SelectedAction < static_cast<int32>(Unit->spec.actions.size());
	return bValid ? &Unit->spec.actions[static_cast<size_t>(SelectedAction)] : nullptr;
}

FVector ADelveFight::ToWorld(const delve::Vec3& Meters) const
{
	return GetActorTransform().TransformPosition(DelveUnits::ToUnreal(Meters) + FVector(0.0, 0.0, FloorLift));
}

FLinearColor ADelveFight::ColorOf(int32 UnitId) const
{
	const delve::Unit* Unit = delve::FindUnit(State, UnitId);
	if (Unit == nullptr)
	{
		return FLinearColor::Gray;
	}
	if (Unit->summonerId != delve::kNoCreature)
	{
		return ColorOf(Unit->summonerId);
	}
	if (Unit->team == delve::kPartyTeam)
	{
		return PartyColors[(Unit->id - 1) % UE_ARRAY_COUNT(PartyColors)]; // the party has the first ids
	}
	// One color for each kind of enemy in the fight.
	TArray<FString> Kinds;
	for (const delve::Unit& Other : State.units)
	{
		if (Other.team == Unit->team)
		{
			Kinds.AddUnique(DelveData::ToString(Other.spec.id));
		}
	}
	return EnemyColors[Kinds.Find(DelveData::ToString(Unit->spec.id)) % UE_ARRAY_COUNT(EnemyColors)];
}

// Input

void ADelveFight::SpawnCamera()
{
	FActorSpawnParameters Parameters;
	Parameters.Owner = this;
	Parameters.ObjectFlags |= RF_Transient;
	ViewCamera = GetWorld()->SpawnActor<ACameraActor>(Parameters);
	UCameraComponent* Lens = ViewCamera->GetCameraComponent();
	Lens->SetFieldOfView(static_cast<float>(CameraFieldOfView));
	Lens->SetConstraintAspectRatio(false);
	// The field of view is measured across the screen, so a tall window shows more floor instead of cutting off the sides.
	Lens->bOverrideAspectRatioAxisConstraint = true;
	Lens->SetAspectRatioAxisConstraint(AspectRatio_MaintainXFOV);
	FPostProcessSettings& Picture = Lens->PostProcessSettings;
	Picture.bOverride_MotionBlurAmount = true;
	Picture.MotionBlurAmount = 0.0f;
	// Fixed exposure. The automatic kind brightens the room until the colors wash out when there is nothing around it.
	Picture.bOverride_AutoExposureMethod = true;
	Picture.AutoExposureMethod = AEM_Manual;
	Picture.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	Picture.AutoExposureApplyPhysicalCameraExposure = false;
	Picture.bOverride_AutoExposureBias = true;
	Picture.AutoExposureBias = Brightness;
}

void ADelveFight::TakeOverPlayer(APlayerController& Player)
{
	Player.ClientSetHUD(ADelveFightHud::StaticClass());
	Player.SetShowMouseCursor(true);
	FInputModeGameAndUI Mode;
	Mode.SetHideCursorDuringCapture(false);
	Mode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	if (const UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
	{
		Mode.SetWidgetToFocus(Viewport->GetGameViewportWidget()); // so the keys work before the first click
	}
	Player.SetInputMode(Mode);
	bTookOver = true;
}

/** Runs every frame, because a pawn or the engine itself can claim the view after the fight has started. */
void ADelveFight::HoldView(APlayerController& Player)
{
	constexpr int32 MostReports = 10;
	Player.bAutoManageActiveCameraTarget = false;
	if (APawn* Pawn = Player.GetPawn())
	{
		Player.UnPossess();
		Pawn->SetActorHiddenInGame(true);
		Pawn->SetActorEnableCollision(false);
	}
	if (!bTookOver)
	{
		TakeOverPlayer(Player);
	}

	const APlayerCameraManager* Manager = Player.PlayerCameraManager;
	const AActor* Target = Player.GetViewTarget();
	if (Target != ViewCamera)
	{
		if (ViewReports < MostReports)
		{
			++ViewReports;
			UE_LOG(LogDelveFight, Log, TEXT("The view was on %s, now on the fight's camera (frame %llu)"), *GetNameSafe(Target), GFrameCounter);
		}
		Player.SetViewTarget(ViewCamera);
	}
	else if (Manager != nullptr && ViewReports < MostReports)
	{
		// The picture follows a frame behind, so only a real difference counts.
		const double Distance = FVector::Dist(Manager->GetCameraLocation(), ViewCamera->GetActorLocation());
		if (Distance > 500.0)
		{
			++ViewReports;
			UE_LOG(LogDelveFight, Warning, TEXT("The picture is taken from %s, but the fight's camera is at %s (style %s, state %s, frame %llu)"),
				*Manager->GetCameraLocation().ToCompactString(), *ViewCamera->GetActorLocation().ToCompactString(), *Manager->CameraStyle.ToString(),
				*Player.GetStateName().ToString(), GFrameCounter);
		}
	}
}

void ADelveFight::SelectAction(int32 ActionIndex)
{
	const delve::Unit* Unit = GetPlayerUnit();
	if (Phase != EDelveFightPhase::Player || Unit == nullptr || !delve::WhyNotUsable(*Unit, static_cast<size_t>(ActionIndex)).empty())
	{
		return;
	}
	bPlacing = false;
	Forecast.Reset();
	if (SelectedAction != ActionIndex)
	{
		SelectedAction = ActionIndex;
		return;
	}
	// Choosing the same action again uses it on the spot if it needs no target, and puts it away otherwise.
	if (delve::TargetingOf(Unit->spec.actions[static_cast<size_t>(ActionIndex)]) == delve::Targeting::Self)
	{
		UseSelectedAction();
	}
	else
	{
		SelectedAction = INDEX_NONE;
	}
}

void ADelveFight::UseSelectedAction()
{
	const delve::Unit* Unit = GetPlayerUnit();
	const delve::ActionSpec* Action = GetSelectedAction();
	if (Unit == nullptr || Action == nullptr)
	{
		return;
	}
	const bool bSelf = delve::TargetingOf(*Action) == delve::Targeting::Self;
	const delve::ActionTarget Target = bSelf ? delve::ActionTarget{Unit->id, Unit->body.feet} : Hover.Target;
	delve::CombatEvents Events;
	const std::shared_ptr<const delve::CardSpec> Card = Action->deckSlot >= 0 ? Unit->spec.deck->cards[static_cast<size_t>(Action->deckSlot)] : nullptr;
	if (delve::UseAction(State, Unit->id, static_cast<size_t>(SelectedAction), Target, Events))
	{
		if (Card != nullptr)
		{
			double Hurt = 0.0;
			double FriendsHurt = 0.0;
			for (const delve::CombatEvent& Event : Events)
			{
				const delve::Unit* Struck = Event.type == delve::CombatEventType::Damaged ? delve::FindUnit(State, Event.targetId) : nullptr;
				(Struck != nullptr && Struck->team == delve::kPartyTeam ? FriendsHurt : Hurt) += Struck != nullptr ? Event.amount : 0.0;
			}
			PlayedCards.Add(FString::Printf(TEXT("%d,%d,%d,%s,%s,%.0f,%.1f,%.1f\n"), Seed, FightNumber, State.round, *DelveData::ToString(Unit->spec.id),
				*DelveData::ToString(Card->id), Card->power, Hurt, FriendsHurt));
		}
		AfterPlayerChoice(Events);
	}
}

void ADelveFight::HandleKeys(ADelveFightHud* Hud)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (Hud != nullptr && Player->WasInputKeyJustPressed(EKeys::H))
	{
		Hud->ToggleHelp();
	}

	// During a fight these need Shift, so a slip doesn't throw the run away.
	const bool bIsFighting = Phase == EDelveFightPhase::Playing || Phase == EDelveFightPhase::Player;
	const bool bShift = Player->IsInputKeyDown(EKeys::LeftShift) || Player->IsInputKeyDown(EKeys::RightShift);
	const bool bNext = Player->WasInputKeyJustPressed(EKeys::N);
	if (Phase == EDelveFightPhase::Over && bWon)
	{
		const FKey Choices[] = {EKeys::One, EKeys::Two, EKeys::Three};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(Choices); ++Index)
		{
			if (Player->WasInputKeyJustPressed(Choices[Index]))
			{
				TakeOffer(Index);
			}
		}
	}
	if (Phase == EDelveFightPhase::Over && bWon && bNext && !bShift)
	{
		NextFight();
		return;
	}
	if (!bIsFighting || bShift)
	{
		const bool bGroup = Player->WasInputKeyJustPressed(EKeys::G);
		const bool bRestart = Player->WasInputKeyJustPressed(EKeys::R);
		if (bNext || bGroup || bRestart)
		{
			if (bIsFighting)
			{
				SaveRoundTimes(TEXT("left"));
			}
			Seed += bNext ? 1 : 0;
			if (bGroup)
			{
				// Each group in turn, then back to a random one each fight.
				TArray<FString> Names = {FString()};
				for (const delve::EnemyGroup& Group : Catalog.enemyGroups)
				{
					Names.Add(DelveData::ToString(Group.name));
				}
				EnemyGroup = Names[(FMath::Max(0, Names.Find(EnemyGroup)) + 1) % Names.Num()];
			}
			NewRun();
			return;
		}
	}

	bTurning = Phase == EDelveFightPhase::Player && SelectedAction == INDEX_NONE && !bPlacing && Player->IsInputKeyDown(EKeys::F);
	if (Phase != EDelveFightPhase::Player)
	{
		return;
	}
	const FKey Numbers[] = {EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine};
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Numbers); ++Index)
	{
		if (Player->WasInputKeyJustPressed(Numbers[Index]))
		{
			const TArray<int32> Visible = GetVisibleActions(*GetPlayerUnit());
			if (Visible.IsValidIndex(Index))
			{
				SelectAction(Visible[Index]);
			}
			return;
		}
	}
	if (Player->WasInputKeyJustPressed(EKeys::Enter))
	{
		EndPlayerTurn();
	}
	else if (Player->WasInputKeyJustPressed(EKeys::P))
	{
		delve::CombatEvents Events;
		delve::TakeAiTurn(State, ActiveUnit, AiPreview.GetValue(), Events);
		bPlayerActs = false;
		AfterPlayerChoice(Events);
	}
}

void ADelveFight::HandleMouse(ADelveFightHud* Hud)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	const bool bPressed = Player->WasInputKeyJustPressed(EKeys::LeftMouseButton);
	if (bPressed && Hud != nullptr && Hud->Click())
	{
		return;
	}
	const delve::Unit* Unit = GetPlayerUnit();
	if (Phase != EDelveFightPhase::Player || Unit == nullptr)
	{
		bPlacing = false;
		return;
	}
	if (Player->WasInputKeyJustPressed(EKeys::RightMouseButton))
	{
		if (!bPlacing)
		{
			SelectedAction = INDEX_NONE;
		}
		bPlacing = false;
		Forecast.Reset();
		return;
	}

	if (bPlacing)
	{
		if (!Player->IsInputKeyDown(EKeys::LeftMouseButton))
		{
			bPlacing = false;
			delve::CombatEvents Events;
			if (delve::MoveUnit(State, Unit->id, Placement, Events, FacingAtEndOfMove(*Unit, Placement)))
			{
				AfterPlayerChoice(Events);
			}
		}
		return;
	}
	if (!bPressed || !Hover.bCanClick)
	{
		return;
	}
	if (SelectedAction != INDEX_NONE)
	{
		UseSelectedAction();
	}
	else if (bTurning)
	{
		delve::CombatEvents Events;
		if (delve::TurnUnit(State, Unit->id, delve::FacingToward(Unit->body.feet, Hover.Floor), Events))
		{
			AfterPlayerChoice(Events);
		}
	}
	else
	{
		bPlacing = true;
		Placement = Hover.Floor;
	}
}

double ADelveFight::FacingAtEndOfMove(const delve::Unit& Unit, const delve::Vec3& Destination) const
{
	if (Hover.bOnFloor && delve::Length(Hover.Floor - Destination) >= SmallestLookDrag)
	{
		return delve::FacingToward(Destination, Hover.Floor);
	}
	// Without a drag, look at the nearest enemy.
	const delve::Unit* Nearest = nullptr;
	for (const delve::Unit& Other : State.units)
	{
		if (Other.team != Unit.team && delve::IsTargetable(Other, Unit.team) &&
			(Nearest == nullptr || delve::Length(Other.body.feet - Destination) < delve::Length(Nearest->body.feet - Destination)))
		{
			Nearest = &Other;
		}
	}
	return Nearest != nullptr ? delve::FacingToward(Destination, Nearest->body.feet) : Unit.facingDegrees;
}

bool ADelveFight::FindPointer(FVector& OutOrigin, FVector& OutDirection) const
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	return Player != nullptr && Player->DeprojectMousePositionToWorld(OutOrigin, OutDirection);
}

void ADelveFight::UpdateHover(const ADelveFightHud* Hud)
{
	Hover = {};
	FVector WorldOrigin;
	FVector WorldDirection;
	if (Phase == EDelveFightPhase::Broken || (Hud != nullptr && !bPlacing && Hud->IsMouseOverPanel()) || !FindPointer(WorldOrigin, WorldDirection))
	{
		return;
	}
	const FTransform Room = GetActorTransform();
	const delve::Vec3 Origin = DelveUnits::ToRules(Room.InverseTransformPosition(WorldOrigin) - FVector(0.0, 0.0, FloorLift));
	const FVector LocalDirection = Room.InverseTransformVectorNoScale(WorldDirection).GetSafeNormal();
	const delve::Vec3 Direction{LocalDirection.X, LocalDirection.Y, LocalDirection.Z};
	if (Direction.z < -1e-3)
	{
		Hover.bOnFloor = true;
		Hover.Floor = Origin + Direction * (-Origin.z / Direction.z);
		Hover.Floor.z = 0.0;
	}

	// Only creatures, so one behind low cover can still be pointed at. Those lying down are as tall as they look.
	delve::CollisionWorld Bodies;
	for (const delve::Unit& Unit : State.units)
	{
		if (const FDelveShownUnit* Shown = Playback.Find(Unit.id); Shown != nullptr && Shown->bOnField)
		{
			delve::Creature Body = Unit.body;
			Body.feet = Shown->Feet;
			Body.radius = Shown->bStanding ? Body.radius : 0.7;
			Body.height = Shown->bStanding ? Body.height : 1.4;
			Bodies.creatures.push_back(Body);
		}
	}
	if (const std::optional<delve::SweepHit> Hit = delve::SweepSphere(Bodies, Origin, Direction, 200.0, 0.08))
	{
		Hover.UnitId = Hit->id;
	}

	const delve::Unit* Unit = GetPlayerUnit();
	if (Phase != EDelveFightPhase::Player || Unit == nullptr)
	{
		return;
	}
	if (GetSelectedAction() != nullptr)
	{
		UpdateActionHover(*Unit);
	}
	else if (Hover.bOnFloor)
	{
		UpdateMoveHover(*Unit);
	}
}

void ADelveFight::UpdateMoveHover(const delve::Unit& Unit)
{
	if (bTurning)
	{
		const double Degrees = delve::DegreesBetween(Unit.facingDegrees, delve::FacingToward(Unit.body.feet, Hover.Floor));
		Hover.MoveMeters = Degrees * delve::kTurnCostPerDegree;
		Hover.bCanClick = Hover.MoveMeters <= Unit.movementLeft;
		Hover.Reason = Hover.bCanClick ? FString() : FString(TEXT("Not enough movement left"));
		return;
	}
	if (!Reach.IsSet() || (Hover.UnitId != delve::kNoCreature && !bPlacing))
	{
		return;
	}
	const delve::WalkPath Path = Reach->PathTo(bPlacing ? Placement : Hover.Floor);
	if (Path.points.size() < 2)
	{
		Hover.Reason = Unit.movementLeft < delve::WalkMap::kCellSize ? TEXT("No movement left") : TEXT("Out of reach");
		return;
	}
	Hover.bCanClick = true;
	Hover.MoveMeters = Path.length;
	for (const delve::Vec3& Point : Path.points)
	{
		Hover.Path.Add(Point);
	}

	// Try it on a copy, only to see who would get a free attack.
	delve::CombatState Trial = State;
	delve::CombatEvents Events;
	delve::MoveUnit(Trial, Unit.id, bPlacing ? Placement : Hover.Floor, Events);
	TArray<FString> Attackers;
	for (const delve::CombatEvent& Event : Events)
	{
		if (Event.type == delve::CombatEventType::Reacted && Event.targetId == Unit.id && Event.amount <= 0.0)
		{
			Attackers.AddUnique(Playback.NameOf(Event.sourceId));
		}
	}
	if (!Attackers.IsEmpty())
	{
		Hover.Warning = TEXT("Opportunity attack from ") + FString::Join(Attackers, TEXT(", "));
	}
}

void ADelveFight::UpdateActionHover(const delve::Unit& Unit)
{
	const delve::ActionSpec& Action = *GetSelectedAction();
	const size_t Index = static_cast<size_t>(SelectedAction);
	const delve::Unit* Pointed = delve::FindUnit(State, Hover.UnitId);
	switch (delve::TargetingOf(Action))
	{
	case delve::Targeting::Self:
		Hover.Target = {Unit.id, Unit.body.feet};
		break;
	case delve::Targeting::Point:
		if (Pointed == nullptr && !Hover.bOnFloor)
		{
			return;
		}
		Hover.Target = {delve::kNoCreature, Pointed != nullptr ? Pointed->body.feet : Hover.Floor};
		break;
	default:
		if (Pointed == nullptr)
		{
			return;
		}
		Hover.Target = delve::AimAt(State, Unit.id, Index, Pointed->id);
		break;
	}
	Hover.Reason = DelveData::ToString(delve::WhyNotTarget(State, Unit.id, Index, Hover.Target));
	Hover.bCanClick = Hover.Reason.IsEmpty();
}

void ADelveFight::UpdateForecast()
{
	if (Phase != EDelveFightPhase::Player || SelectedAction == INDEX_NONE || !Hover.bCanClick)
	{
		Forecast.Reset();
		return;
	}
	if (!Forecast.IsSet() || ForecastAction != SelectedAction || !IsSameTarget(ForecastTarget, Hover.Target))
	{
		ForecastAction = SelectedAction;
		ForecastTarget = Hover.Target;
		Forecast.Emplace(State, ActiveUnit, static_cast<size_t>(SelectedAction), Hover.Target, static_cast<uint64>(FMath::Max(0, Seed)));
	}
	const double Deadline = FPlatformTime::Seconds() + ForecastSecondsPerFrame;
	while (Forecast->SampleCount() < ForecastSamples && FPlatformTime::Seconds() < Deadline)
	{
		Forecast->AddSamples(5);
	}
}

void ADelveFight::UpdateCamera(float DeltaSeconds)
{
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	if (Player != nullptr)
	{
		const auto Axis = [Player](const FKey& Plus, const FKey& Minus)
		{ return (Player->IsInputKeyDown(Plus) ? 1.0 : 0.0) - (Player->IsInputKeyDown(Minus) ? 1.0 : 0.0); };
		const double Forward = Axis(EKeys::W, EKeys::S);
		const double Right = Axis(EKeys::D, EKeys::A);
		if (Forward != 0.0 || Right != 0.0)
		{
			CameraGoal.Reset();
			CameraFocus = CameraFocus + (Along(CameraYaw) * Forward + Along(CameraYaw + 90.0) * Right) * (CameraDistance * 0.7 * DeltaSeconds);
			CameraFocus.x = FMath::Clamp(CameraFocus.x, State.bounds.minX, State.bounds.maxX);
			CameraFocus.y = FMath::Clamp(CameraFocus.y, State.bounds.minY, State.bounds.maxY);
		}
		CameraYaw += Axis(EKeys::Q, EKeys::E) * 100.0 * DeltaSeconds;
		if (Player->IsInputKeyDown(EKeys::MiddleMouseButton))
		{
			double DeltaX = 0.0;
			double DeltaY = 0.0;
			Player->GetInputMouseDelta(DeltaX, DeltaY);
			CameraYaw += DeltaX * 3.0;
		}
		const double Zoom = (Player->WasInputKeyJustPressed(EKeys::MouseScrollUp) ? 0.88 : 1.0) * (Player->WasInputKeyJustPressed(EKeys::MouseScrollDown) ? 1.14 : 1.0);
		CameraDistance = FMath::Clamp(CameraDistance * Zoom, 7.0, 45.0);
	}
	if (CameraGoal.IsSet())
	{
		const delve::Vec3 Left = CameraGoal.GetValue() - CameraFocus;
		CameraFocus = CameraFocus + Left * FMath::Min(1.0, DeltaSeconds * 5.0);
		if (delve::Length(Left) < 0.05)
		{
			CameraGoal.Reset();
		}
	}
	const double Pitch = FMath::DegreesToRadians(CameraPitch);
	const delve::Vec3 Offset = Along(CameraYaw) * (-CameraDistance * FMath::Cos(Pitch)) + delve::Vec3{0.0, 0.0, CameraDistance * FMath::Sin(Pitch)};
	const FQuat Rotation = GetActorQuat() * FRotator(-CameraPitch, CameraYaw, 0.0).Quaternion();
	ViewCamera->SetActorLocationAndRotation(ToWorld(CameraFocus + Offset), Rotation);
}

// Shapes

UMaterialInstanceDynamic* ADelveFight::MakeMaterial(const FLinearColor& Color)
{
	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(ShapeMaterial, this);
	Material->SetVectorParameterValue(TEXT("Color"), Color);
	return Material;
}

/** Location and scale are in Unreal units, for meshes that are one meter across. */
UStaticMeshComponent* ADelveFight::AddShape(USceneComponent* Parent, UStaticMesh* Mesh, UMaterialInterface* Material, const FVector& Location, const FVector& Scale)
{
	UStaticMeshComponent* Shape = NewObject<UStaticMeshComponent>(this);
	Shape->SetupAttachment(Parent);
	Shape->SetStaticMesh(Mesh);
	Shape->SetMaterial(0, Material);
	Shape->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Shape->SetRelativeLocation(Location);
	Shape->SetRelativeScale3D(Scale);
	Shape->RegisterComponent();
	Shapes.Add(Shape);
	return Shape;
}

void ADelveFight::ClearShapes()
{
	for (USceneComponent* Shape : Shapes)
	{
		if (Shape != nullptr)
		{
			Shape->DestroyComponent();
		}
	}
	Shapes.Reset();
	UnitShapes.Reset();
	RaisedWalls.Reset();
}

void ADelveFight::LightRoom()
{
	for (TActorIterator<ADirectionalLight> Light(GetWorld()); Light; ++Light)
	{
		Light->GetLightComponent()->SetVisibility(false);
	}
	const auto AddLight = [this](const FRotator& Rotation, float Intensity, bool bShadows)
	{
		UDirectionalLightComponent* Light = NewObject<UDirectionalLightComponent>(this);
		Light->SetupAttachment(SceneRoot);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetRelativeRotation(Rotation);
		Light->SetIntensity(Intensity);
		Light->SetCastShadows(bShadows);
		Light->RegisterComponent();
	};
	AddLight(FRotator(-89.0, 0.0, 0.0), 10.0f, true);
	AddLight(FRotator(-35.0, 20.0, 0.0), 1.0f, false); // a little on the sides that face the camera
}

void ADelveFight::BuildRoom()
{
	UMaterialInterface* FloorMaterial = MakeMaterial(FLinearColor(0.06f, 0.065f, 0.075f));
	UMaterialInterface* WallMaterial = MakeMaterial(FLinearColor(0.12f, 0.13f, 0.15f));
	UMaterialInterface* CoverMaterial = MakeMaterial(FLinearColor(0.35f, 0.30f, 0.24f));
	const delve::WalkBounds& Bounds = State.bounds;
	for (const delve::Obstacle& Obstacle : State.world.obstacles)
	{
		if (Obstacle.ownerId != delve::kNoCreature)
		{
			continue; // a carried shield, drawn with its owner
		}
		const bool bFloor = Obstacle.center.z < 0.0;
		const bool bOutside = Obstacle.center.x < Bounds.minX || Obstacle.center.x > Bounds.maxX || Obstacle.center.y < Bounds.minY ||
			Obstacle.center.y > Bounds.maxY;
		delve::Vec3 Center = Obstacle.center;
		delve::Vec3 Size = Obstacle.halfSize * 2.0;
		if (!bFloor && bOutside)
		{
			Size.z = CurbHeight;
			Center.z = CurbHeight * 0.5;
		}
		UStaticMeshComponent* Shape = AddShape(SceneRoot, CubeMesh, bFloor ? FloorMaterial : bOutside ? WallMaterial : CoverMaterial,
			DelveUnits::ToUnreal(Center) + FVector(0.0, 0.0, FloorLift), FVector(Size.x, Size.y, Size.z));
		Shape->SetRelativeRotation(FRotator(0.0, Obstacle.yawDegrees, 0.0));
	}
}

void ADelveFight::BuildUnits()
{
	for (const delve::Unit& Unit : State.units)
	{
		USceneComponent* Root = NewObject<USceneComponent>(this);
		Root->SetupAttachment(SceneRoot);
		Root->RegisterComponent();
		Shapes.Add(Root);

		const double Height = Unit.body.height;
		const double Width = Unit.body.radius * 2.0;
		FDelveUnitShapes& Made = UnitShapes.Add(Unit.id);
		Made.Root = Root;
		Made.BodyMaterial = MakeMaterial(ColorOf(Unit.id));
		Made.BaseMaterial = MakeMaterial(Unit.team == delve::kPartyTeam ? PartyTeamColor : EnemyTeamColor);
		Made.Body = AddShape(Root, CylinderMesh, Made.BodyMaterial, FVector(0.0, 0.0, Height * 38.0), FVector(Width * 0.8, Width * 0.8, Height * 0.7));
		Made.Head = AddShape(Root, SphereMesh, Made.BodyMaterial, FVector(0.0, 0.0, Height * 87.0), FVector(Height * 0.2));
		Made.Nose = AddShape(Root, CubeMesh, Made.BaseMaterial, FVector(Height * 12.0, 0.0, Height * 87.0), FVector(0.22, 0.09, 0.09));
		Made.Shield = AddShape(Root, CubeMesh, Made.BaseMaterial, FVector(Unit.body.radius * 100.0 + 12.0, 0.0, 70.0), FVector(0.06, 0.8, 1.1));
		Made.Base = AddShape(Root, CylinderMesh, Made.BaseMaterial, FVector(0.0, 0.0, 1.5), FVector(Width * 1.25, Width * 1.25, 0.03));
	}
	for (const delve::Obstacle& Obstacle : State.world.obstacles)
	{
		// Show carried shields at the size the rules give them.
		const delve::Unit* Holder = delve::FindUnit(State, Obstacle.ownerId);
		const FDelveUnitShapes* Made = Holder != nullptr ? UnitShapes.Find(Holder->id) : nullptr;
		if (Made != nullptr)
		{
			const delve::Vec3 Offset = Obstacle.center - Holder->body.feet;
			Made->Shield->SetRelativeLocation(FVector(FVector2D(Offset.x, Offset.y).Size(), 0.0, Offset.z) * DelveUnits::CentimetersPerMeter);
			Made->Shield->SetRelativeScale3D(FVector(Obstacle.halfSize.x, Obstacle.halfSize.y, Obstacle.halfSize.z) * 2.0);
		}
	}
}

void ADelveFight::UpdateRaisedWalls()
{
	TSet<int32> Standing;
	for (const delve::RaisedWall& Wall : State.walls)
	{
		Standing.Add(Wall.obstacleId);
		if (RaisedWalls.Contains(Wall.obstacleId))
		{
			continue;
		}
		for (const delve::Obstacle& Obstacle : State.world.obstacles)
		{
			if (Obstacle.id == Wall.obstacleId)
			{
				const delve::Vec3 Size = Obstacle.halfSize * 2.0;
				UStaticMeshComponent* Shape = AddShape(SceneRoot, CubeMesh, MakeMaterial(FLinearColor(0.2f, 0.7f, 1.0f)),
					DelveUnits::ToUnreal(Obstacle.center) + FVector(0.0, 0.0, FloorLift), FVector(Size.x, Size.y, Size.z));
				Shape->SetRelativeRotation(FRotator(0.0, Obstacle.yawDegrees, 0.0));
				RaisedWalls.Add(Wall.obstacleId, Shape);
			}
		}
	}
	for (auto Wall = RaisedWalls.CreateIterator(); Wall; ++Wall)
	{
		if (!Standing.Contains(Wall.Key()))
		{
			Shapes.Remove(Wall.Value());
			Wall.Value()->DestroyComponent();
			Wall.RemoveCurrent();
		}
	}
}

void ADelveFight::UpdateUnitShapes()
{
	for (const FDelveShownUnit& Unit : Playback.GetUnits())
	{
		const FDelveUnitShapes* Made = UnitShapes.Find(Unit.Id);
		if (Made == nullptr)
		{
			continue;
		}
		Made->Root->SetRelativeLocation(DelveUnits::ToUnreal(Unit.Feet + Unit.Lunge) + FVector(0.0, 0.0, Unit.bStanding ? FloorLift : FloorLift + 25.0));
		Made->Root->SetRelativeRotation(FRotator(Unit.bStanding ? 0.0 : 90.0, Unit.FacingDegrees, 0.0));
		Made->Body->SetVisibility(Unit.bOnField);
		Made->Head->SetVisibility(Unit.bOnField);
		Made->Nose->SetVisibility(Unit.bOnField);
		Made->Base->SetVisibility(Unit.bOnField && Unit.bStanding);
		Made->Shield->SetVisibility(Unit.bOnField && Unit.bCarriesShield);

		FLinearColor Color = ColorOf(Unit.Id);
		if (!Unit.bStanding)
		{
			Color = Color * 0.15f;
		}
		else if (Unit.bSneaking)
		{
			Color = Color * 0.3f;
		}
		Made->BodyMaterial->SetVectorParameterValue(TEXT("Color"), FMath::Lerp(Color, FLinearColor::White, static_cast<float>(Unit.HitFlash)));
	}
}

// Lines and effects

void ADelveFight::DrawCircle(const delve::Vec3& Center, double Radius, const FColor& Color, float Thickness) const
{
	const FVector Forward = GetActorTransform().TransformVectorNoScale(FVector::ForwardVector);
	const FVector Right = GetActorTransform().TransformVectorNoScale(FVector::RightVector);
	DrawDebugCircle(GetWorld(), ToWorld({Center.x, Center.y, Center.z + GuideHeight}), Radius * DelveUnits::CentimetersPerMeter, 48, Color, false,
		-1.0f, 0, Thickness, Forward, Right, false);
}

void ADelveFight::DrawFacing(const delve::Vec3& Feet, double Degrees, const FColor& Color) const
{
	const delve::Vec3 Base = Feet + delve::Vec3{0.0, 0.0, GuideHeight};
	DrawDebugDirectionalArrow(GetWorld(), ToWorld(Base + Along(Degrees) * 0.45), ToWorld(Base + Along(Degrees) * 1.4), 40.0f, Color, false, -1.0f, 0, 4.0f);
}

void ADelveFight::DrawMoveArea() const
{
	for (const TPair<delve::Vec3, delve::Vec3>& Side : ReachOutline)
	{
		DrawDebugLine(GetWorld(), ToWorld(Side.Key), ToWorld(Side.Value), MoveColor, false, -1.0f, 0, 3.0f);
	}
}

void ADelveFight::DrawGuides() const
{
	for (const delve::HazardArea& Hazard : ShownHazards)
	{
		for (const double Share : {0.25, 0.5, 0.75, 1.0})
		{
			DrawCircle(Hazard.center, Hazard.radius * Share, FColor(255, 90, 30), 4.0f);
		}
	}
	for (const delve::SanctuaryArea& Area : ShownSanctuaries)
	{
		DrawCircle(Area.center, Area.radius, FColor(255, 240, 160), 4.0f);
	}
	if (const FDelveShownUnit* Active = Playback.Find(ActiveUnit); Active != nullptr && Active->bStanding)
	{
		DrawCircle(Active->Feet, 0.55, FColor::White, 5.0f);
	}

	const delve::Unit* Unit = GetPlayerUnit();
	if (Phase != EDelveFightPhase::Player || Unit == nullptr)
	{
		return;
	}
	if (const delve::ActionSpec* Action = GetSelectedAction())
	{
		DrawActionGuides(*Unit, *Action);
		return;
	}
	DrawMoveArea();
	if (bTurning && Hover.bOnFloor)
	{
		DrawFacing(Unit->body.feet, delve::FacingToward(Unit->body.feet, Hover.Floor), Hover.bCanClick ? PathColor : BlockedColor);
		return;
	}
	const FVector Lift(0.0, 0.0, GuideHeight * DelveUnits::CentimetersPerMeter);
	for (int32 Index = 0; Index + 1 < Hover.Path.Num(); ++Index)
	{
		DrawDebugLine(GetWorld(), ToWorld(Hover.Path[Index]) + Lift, ToWorld(Hover.Path[Index + 1]) + Lift, PathColor, false, -1.0f, 0, 4.0f);
	}
	if (Hover.bCanClick)
	{
		const delve::Vec3 End = bPlacing ? Placement : Hover.Floor;
		DrawCircle(End, Unit->body.radius, PathColor);
		DrawFacing(End, FacingAtEndOfMove(*Unit, End), PathColor);
	}
}

void ADelveFight::DrawActionGuides(const delve::Unit& Unit, const delve::ActionSpec& Action) const
{
	const delve::Vec3& Feet = Unit.body.feet;
	const delve::Targeting Targeting = delve::TargetingOf(Action);
	const bool bAimsAtPoint = Targeting == delve::Targeting::Point;
	const FColor Color = Hover.bCanClick ? RangeColor : BlockedColor;

	if (Targeting == delve::Targeting::Self)
	{
		DrawCircle(Feet, FMath::Max(Action.radius, 0.7), RangeColor);
		return;
	}
	if (Action.kind == delve::ActionKind::RaiseWall)
	{
		if (Hover.bOnFloor)
		{
			const double Facing = delve::FacingToward(Feet, Hover.Target.point);
			const delve::Vec3 Middle = Feet + Along(Facing) * (Unit.body.radius + 0.25) + delve::Vec3{0.0, 0.0, 0.8};
			DrawDebugBox(GetWorld(), ToWorld(Middle), FVector(8.0, Action.radius * DelveUnits::CentimetersPerMeter, 80.0),
				GetActorQuat() * FQuat(FRotator(0.0, Facing, 0.0)), Color, false, -1.0f, 0, 3.0f);
		}
		return;
	}
	// Range to a unit is measured between bodies, so the ring shows where its center can be.
	DrawCircle(Feet, Action.range + (bAimsAtPoint ? 0.0 : Unit.body.radius * 2.0), RangeColor);

	const delve::Unit* Pointed = delve::FindUnit(State, Hover.Target.unitId);
	if (bAimsAtPoint && Hover.bOnFloor)
	{
		DrawCircle(Hover.Target.point, FMath::Max(Action.radius, 0.35), Hover.bCanClick ? AreaColor : BlockedColor, 5.0f);
		if (Action.fragments > 0)
		{
			DrawCircle(Hover.Target.point, delve::kFragmentRange, Hover.bCanClick ? AreaColor : BlockedColor, 1.5f);
		}
	}
	else if (Pointed != nullptr)
	{
		DrawCircle(Pointed->body.feet, Pointed->body.radius + 0.25, Color, 5.0f);
		if (!Hover.bCanClick)
		{
			return;
		}
		if (Action.kind == delve::ActionKind::Projectile)
		{
			const FVector Muzzle = ToWorld(delve::MuzzlePosition(Unit.body));
			const FVector Target = ToWorld(Hover.Target.point);
			const delve::ShotSpec Shot = delve::ShotFor(State, Unit, Action, Pointed->id);
			const float HalfAngle = static_cast<float>(FMath::DegreesToRadians(Shot.coneHalfAngleDegrees));
			DrawDebugCone(GetWorld(), Muzzle, (Target - Muzzle).GetSafeNormal(), static_cast<float>(FVector::Dist(Muzzle, Target)), HalfAngle,
				HalfAngle, 16, RangeColor, false, -1.0f, 0, 1.0f);
		}
		else if (Action.kind == delve::ActionKind::Melee)
		{
			// Everyone else the swing would reach, friends included.
			for (const int Id : delve::MeleeTargets(State, Unit.body, Action, Pointed->id))
			{
				const delve::Unit* Struck = delve::FindUnit(State, Id);
				if (Struck != nullptr && Id != Pointed->id)
				{
					DrawCircle(Struck->body.feet, Struck->body.radius + 0.25, AreaColor, 5.0f);
				}
			}
		}
	}
}

void ADelveFight::DrawEffects() const
{
	for (const FDelveTracer& Tracer : Playback.GetTracers())
	{
		const double Share = Tracer.FlightTime > 0.0 ? FMath::Min(1.0, Tracer.Age / Tracer.FlightTime) : 1.0;
		const delve::Vec3 Head = Tracer.From + (Tracer.To - Tracer.From) * Share;
		const FColor Color = Tracer.bFromParty ? PartyShotColor : EnemyShotColor;
		DrawDebugLine(GetWorld(), ToWorld(Tracer.From), ToWorld(Head), Color, false, -1.0f, 0, 2.0f);
		DrawDebugSphere(GetWorld(), ToWorld(Head), 5.0f, 8, Color, false, -1.0f, 0, 1.0f);
	}
	for (const FDelveBlast& Blast : Playback.GetBlasts())
	{
		const double Radius = Blast.Radius * FMath::Min(1.0, 0.3 + Blast.Age * 5.0);
		DrawDebugSphere(GetWorld(), ToWorld(Blast.Center), static_cast<float>(Radius * DelveUnits::CentimetersPerMeter), 20, AreaColor, false, -1.0f, 0, 2.0f);
	}
}
