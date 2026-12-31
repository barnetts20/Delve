#include "DelveFightHud.h"

#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Rendering/SlateRenderer.h"
#include "UObject/ConstructorHelpers.h"

#include "DelveCore/Cards.h"
#include "DelveCore/PlayerTurn.h"
#include "DelveColors.h"
#include "DelveData.h"
#include "DelveFight.h"

namespace
{
	const FLinearColor PanelColor(0.015f, 0.018f, 0.025f, 0.82f);
	const FLinearColor ButtonColor(0.05f, 0.065f, 0.09f, 0.95f);
	const FLinearColor HotColor(0.09f, 0.13f, 0.19f, 0.98f);
	const FLinearColor CardColor(0.045f, 0.035f, 0.085f, 0.97f);
	const FLinearColor BlockedCardColor(0.03f, 0.03f, 0.035f, 0.97f);
	const FLinearColor ChosenColor(0.16f, 0.10f, 0.015f, 0.98f);
	const FLinearColor TextColor = DelveColors::Screen(0.94f, 0.95f, 0.97f);
	const FLinearColor DimColor = DelveColors::Screen(0.66f, 0.69f, 0.74f);
	const FLinearColor GoodColor = DelveColors::Screen(0.35f, 0.80f, 0.42f);
	const FLinearColor BadColor = DelveColors::Screen(0.93f, 0.33f, 0.27f);
	const FLinearColor WarnColor = DelveColors::Screen(1.0f, 0.76f, 0.30f);
	const FLinearColor ShieldColor = DelveColors::Screen(0.40f, 0.70f, 1.0f);
	const FLinearColor PartyColor = DelveColors::Screen(0.55f, 0.78f, 1.0f);
	const FLinearColor EnemyColor = DelveColors::Screen(1.0f, 0.58f, 0.50f);

	FString Meters(double Value) { return FString::Printf(TEXT("%.1f m"), Value); }
	FString Clock(double Seconds)
	{
		const int32 Whole = FMath::RoundToInt32(Seconds);
		return FString::Printf(TEXT("%d:%02d"), Whole / 60, Whole % 60);
	}

	const TCHAR* DamageName(size_t Type)
	{
		static const TCHAR* Names[] = {TEXT("Plain"), TEXT("Slashing"), TEXT("Piercing"), TEXT("Blunt"), TEXT("Heat"), TEXT("Cold"),
			TEXT("Electric"), TEXT("Caustic"), TEXT("Poison"), TEXT("Psychic"), TEXT("Holy")};
		static_assert(UE_ARRAY_COUNT(Names) == static_cast<size_t>(delve::DamageType::Count));
		return Names[Type];
	}
}

ADelveFightHud::ADelveFightHud()
{
	static ConstructorHelpers::FObjectFinder<UFont> Roboto(TEXT("/Engine/EngineFonts/Roboto"));
	TextFont = Roboto.Object;
}

// Drawing tools

FSlateFontInfo ADelveFightHud::FontOf(float Size) const
{
	// The canvas skips text without a font asset, so a plain Slate font style isn't enough here.
	return FSlateFontInfo(TextFont, FMath::Max(6.0f, Size * Ui), TEXT("Regular"));
}

bool ADelveFightHud::ReadMouse(FVector2D& OutMouse) const
{
	const APlayerController* Player = GetOwningPlayerController();
	double X = 0.0;
	double Y = 0.0;
	int32 Width = 0;
	int32 Height = 0;
	if (Player == nullptr || !Player->GetMousePosition(X, Y))
	{
		return false;
	}
	Player->GetViewportSize(Width, Height);
	if (Width <= 0 || Height <= 0)
	{
		return false;
	}
	OutMouse = FVector2D(X * Screen.X / Width, Y * Screen.Y / Height);
	return true;
}

void ADelveFightHud::Panel(const FBox2D& Area, const FLinearColor& Color)
{
	DrawRect(Color, static_cast<float>(Area.Min.X), static_cast<float>(Area.Min.Y), static_cast<float>(Area.GetSize().X), static_cast<float>(Area.GetSize().Y));
}

void ADelveFightHud::Bar(const FBox2D& Area, double Share, const FLinearColor& Color)
{
	Panel(Area, FLinearColor(0.0f, 0.0f, 0.0f, 0.75f));
	const FVector2D Inset(1.0, 1.0);
	FBox2D Fill(Area.Min + Inset, Area.Max - Inset);
	Fill.Max.X = Fill.Min.X + Fill.GetSize().X * FMath::Clamp(Share, 0.0, 1.0);
	Panel(Fill, Color);
}

/** Small squares, one for each point. Returns where they end. */
double ADelveFightHud::Pips(const FVector2D& At, int32 Filled, int32 Total, const FLinearColor& Color)
{
	const double Size = 10.0 * Ui;
	const double Step = 14.0 * Ui;
	for (int32 Index = 0; Index < Total; ++Index)
	{
		const FVector2D Corner = At + FVector2D(Step * Index, 0.0);
		Panel(FBox2D(Corner, Corner + FVector2D(Size, Size)), Index < Filled ? Color : FLinearColor(0.04f, 0.045f, 0.055f));
	}
	return At.X + Step * Total;
}

FVector2D ADelveFightHud::Measure(const FString& Text, float Size) const
{
	const FSlateFontInfo Font = FontOf(Size);
	return FVector2D(FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, Font));
}

void ADelveFightHud::Write(const FString& Text, const FVector2D& At, float Size, const FLinearColor& Color, bool bCenter)
{
	const FSlateFontInfo Font = FontOf(Size);
	const FVector2D Start = bCenter ? FVector2D(At.X - Measure(Text, Size).X * 0.5, At.Y) : At;
	FCanvasTextItem Item(FVector2D(FMath::RoundToDouble(Start.X), FMath::RoundToDouble(Start.Y)), FText::FromString(Text), Font, Color);
	Item.EnableShadow(FLinearColor(0.0f, 0.0f, 0.0f, 0.8f));
	Canvas->DrawItem(Item);
}

TArray<FString> ADelveFightHud::Wrap(const FString& Text, float Size, float Width) const
{
	TArray<FString> Words;
	Text.ParseIntoArray(Words, TEXT(" "));
	TArray<FString> Lines;
	for (const FString& Word : Words)
	{
		if (!Lines.IsEmpty() && Measure(Lines.Last() + TEXT(" ") + Word, Size).X <= Width)
		{
			Lines.Last() += TEXT(" ") + Word;
		}
		else
		{
			Lines.Add(Word);
		}
	}
	return Lines;
}

/** The first line stands out. The box always stays on the screen. */
void ADelveFightHud::Tooltip(const TArray<FString>& Lines, const FVector2D& At, bool bAbove)
{
	const double Pad = 8.0 * Ui;
	const double LineHeight = 19.0 * Ui;
	double Width = 0.0;
	for (const FString& Line : Lines)
	{
		Width = FMath::Max(Width, Measure(Line, 11.0f).X);
	}
	const FVector2D Size(Width + Pad * 2.0, LineHeight * Lines.Num() + Pad * 2.0);
	FVector2D Corner = bAbove ? At - FVector2D(0.0, Size.Y) : At;
	Corner.X = FMath::Clamp(Corner.X, 0.0, FMath::Max(0.0, Screen.X - Size.X));
	Corner.Y = FMath::Clamp(Corner.Y, 0.0, FMath::Max(0.0, Screen.Y - Size.Y));
	Panel(FBox2D(Corner, Corner + Size), FLinearColor(0.01f, 0.012f, 0.018f, 0.94f));
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		Write(Lines[Index], Corner + FVector2D(Pad, Pad + LineHeight * Index), 11.0f, Index == 0 ? TextColor : DimColor);
	}
}

// Clicks

bool ADelveFightHud::IsMouseOverPanel() const
{
	FVector2D Pointer;
	return ReadMouse(Pointer) && Panels.ContainsByPredicate([&Pointer](const FBox2D& Area) { return Area.IsInside(Pointer); });
}

bool ADelveFightHud::Click()
{
	FVector2D Pointer;
	if (!Fight.IsValid() || !ReadMouse(Pointer))
	{
		return false;
	}
	const FButton* Pressed = Buttons.FindByPredicate([&Pointer](const FButton& Button) { return Button.Area.IsInside(Pointer); });
	if (Pressed == nullptr)
	{
		return IsMouseOverPanel();
	}
	if (Pressed->Action >= FirstOffer)
	{
		Fight->TakeOffer(Pressed->Action - FirstOffer);
	}
	else if (Pressed->Action == EndTurn)
	{
		Fight->EndPlayerTurn();
	}
	else
	{
		Fight->SelectAction(Pressed->Action);
	}
	return true;
}

// The interface

void ADelveFightHud::DrawHUD()
{
	Super::DrawHUD();
	Buttons.Reset();
	Panels.Reset();
	if (Canvas == nullptr || !Fight.IsValid() || !FSlateApplication::IsInitialized())
	{
		return;
	}
	Screen = FVector2D(Canvas->SizeX, Canvas->SizeY);
	Ui = FMath::Clamp(static_cast<float>(Screen.Y / 1080.0), 0.6f, 2.5f);
	if (!ReadMouse(Mouse))
	{
		Mouse = FVector2D(-1000.0, -1000.0);
	}

	if (Fight->GetPhase() == EDelveFightPhase::Broken)
	{
		Write(TEXT("The fight can't start"), FVector2D(Screen.X * 0.5, Screen.Y * 0.4), 24.0f, BadColor, true);
		Write(Fight->GetProblem(), FVector2D(Screen.X * 0.5, Screen.Y * 0.4 + 44.0 * Ui), 14.0f, TextColor, true);
		Write(TEXT("Fix it and press R"), FVector2D(Screen.X * 0.5, Screen.Y * 0.4 + 74.0 * Ui), 12.0f, DimColor, true);
		return;
	}
	DrawUnitLabels();
	DrawFloatingTexts();
	DrawRoundInfo();
	DrawTurnOrder();
	DrawLog();
	DrawHelp();
	DrawUnitDetails();
	DrawActionBar();
	DrawPointerInfo();
	DrawResult();
}

void ADelveFightHud::DrawUnitLabels()
{
	for (const FDelveShownUnit& Unit : Fight->GetPlayback().GetUnits())
	{
		if (!Unit.bOnField)
		{
			continue;
		}
		const FVector At = Project(Fight->ToWorld(Unit.Feet + delve::Vec3{0.0, 0.0, Unit.bStanding ? 2.15 : 0.9}));
		if (At.Z <= 0.0)
		{
			continue; // behind the camera
		}
		const FVector2D Center(At.X, At.Y);
		const FLinearColor& NameColor = Unit.Team == delve::kPartyTeam ? PartyColor : EnemyColor;
		if (!Unit.bStanding)
		{
			if (Unit.Team == delve::kPartyTeam)
			{
				Write(Unit.Name + TEXT(" (down)"), Center, 9.0f, DimColor, true);
			}
			continue;
		}
		const double Width = 62.0 * Ui;
		const FVector2D Corner(Center.X - Width * 0.5, Center.Y);
		Write(Unit.Name + (Unit.bSneaking ? TEXT(" (hidden)") : TEXT("")), Center - FVector2D(0.0, 16.0 * Ui), 9.0f, NameColor, true);
		Bar(FBox2D(Corner, Corner + FVector2D(Width, 8.0 * Ui)), Unit.Health / Unit.MaxHealth, Unit.Team == delve::kPartyTeam ? GoodColor : BadColor);
		if (Unit.Shield > 0.5)
		{
			const FVector2D Below = Corner + FVector2D(0.0, 8.0 * Ui);
			Bar(FBox2D(Below, Below + FVector2D(Width, 5.0 * Ui)), Unit.Shield / Unit.MaxHealth, ShieldColor);
		}
	}
}

void ADelveFightHud::DrawFloatingTexts()
{
	for (const FDelveFloatingText& Text : Fight->GetPlayback().GetTexts())
	{
		const FVector At = Project(Fight->ToWorld(Text.At + delve::Vec3{0.0, 0.0, 0.5 + Text.Age * 0.6}));
		if (At.Z > 0.0)
		{
			FLinearColor Color = Text.Color;
			Color.A = static_cast<float>(FMath::Clamp(2.4 - Text.Age * 1.8, 0.0, 1.0));
			Write(Text.Text, FVector2D(At.X, At.Y), 13.0f, Color, true);
		}
	}
}

void ADelveFightHud::DrawRoundInfo()
{
	const TArray<FDelveRoundTime>& Times = Fight->GetRoundTimes();
	if (Times.IsEmpty())
	{
		return;
	}
	const FBox2D Area(FVector2D(12.0, 12.0) * Ui, FVector2D(300.0, 92.0) * Ui);
	Panel(Area, PanelColor);
	Write(FString::Printf(TEXT("Fight %d, round %d"), Fight->GetFightNumber(), Times.Last().Round), FVector2D(24.0, 18.0) * Ui, 14.0f, TextColor);
	Write(Fight->GetEnemyName(), FVector2D(214.0, 21.0) * Ui, 11.0f, DimColor);
	Write(FString::Printf(TEXT("This round %s  (you %s)"), *Clock(Times.Last().Total()), *Clock(Times.Last().PlayerSeconds)), FVector2D(24.0, 48.0) * Ui,
		11.0f, TextColor);
	const int32 Left = Fight->GetFightsUntilRestored();
	const FString Rest = Fight->GetPhase() == EDelveFightPhase::Over || Left <= 0 ? FString::Printf(TEXT("Seed %d"), Fight->Seed)
		: Left == 1 ? FString::Printf(TEXT("Level %d. Win this to be restored"), Fight->GetPartyLevel())
					: FString::Printf(TEXT("Level %d. Restored after %d wins"), Fight->GetPartyLevel(), Left);
	Write(Rest, FVector2D(24.0, 68.0) * Ui, 11.0f, DimColor);
}

void ADelveFightHud::DrawTurnOrder()
{
	const delve::CombatState& State = Fight->GetState();
	TArray<const FDelveShownUnit*> Order;
	for (const int Id : State.turnOrder)
	{
		if (const FDelveShownUnit* Unit = Fight->GetPlayback().Find(Id); Unit != nullptr && Unit->bOnField && Unit->bStanding)
		{
			Order.Add(Unit);
		}
	}
	const int32 Active = State.turnIndex >= 0 && State.turnIndex < static_cast<int32>(State.turnOrder.size())
		? State.turnOrder[static_cast<size_t>(State.turnIndex)]
		: delve::kNoCreature;

	// Shrinks to stay clear of the panels in both upper corners.
	const double Gap = 4.0 * Ui;
	const double Width = FMath::Min(104.0 * Ui, (Screen.X - 640.0 * Ui) / FMath::Max(1, Order.Num()) - Gap);
	FVector2D Corner(Screen.X * 0.5 - (Width + Gap) * Order.Num() * 0.5, 12.0 * Ui);
	for (const FDelveShownUnit* Unit : Order)
	{
		const FBox2D Area(Corner, Corner + FVector2D(Width, 42.0 * Ui));
		Panel(Area, Unit->Id == Active ? ChosenColor : PanelColor);
		Panel(FBox2D(Corner, Corner + FVector2D(4.0 * Ui, 42.0 * Ui)), Fight->ColorOf(Unit->Id));
		FString Name = Unit->Name;
		while (Name.Len() > 3 && Measure(Name, 9.0f).X > Width - 14.0 * Ui)
		{
			Name.LeftChopInline(1);
		}
		Write(Name, Corner + FVector2D(9.0, 5.0) * Ui, 9.0f, Unit->Team == delve::kPartyTeam ? PartyColor : EnemyColor);
		const FVector2D BarCorner = Corner + FVector2D(9.0, 27.0) * Ui;
		Bar(FBox2D(BarCorner, FVector2D(Corner.X + Width - 6.0 * Ui, BarCorner.Y + 8.0 * Ui)), Unit->Health / Unit->MaxHealth,
			Unit->Team == delve::kPartyTeam ? GoodColor : BadColor);
		Corner.X += Width + Gap;
	}
}

void ADelveFightHud::DrawActionBar()
{
	const delve::Unit* Unit = Fight->GetPlayerUnit();
	if (Unit == nullptr || Fight->GetPhase() == EDelveFightPhase::Over)
	{
		return;
	}
	const bool bReady = Fight->GetPhase() == EDelveFightPhase::Player;
	TArray<int32> Kit;
	TArray<int32> Hand;
	for (const int32 Index : Fight->GetVisibleActions(*Unit))
	{
		(Unit->spec.actions[static_cast<size_t>(Index)].deckSlot >= 0 ? Hand : Kit).Add(Index);
	}
	const int32 Count = Kit.Num();
	const FVector2D Size = FVector2D(132.0, 62.0) * Ui;
	const double Gap = 5.0 * Ui;
	const double EndWidth = 104.0 * Ui;
	const double StatHeight = 30.0 * Ui;
	const double Total = (Size.X + Gap) * Count + EndWidth;
	const FVector2D Corner((Screen.X - Total) * 0.5, Screen.Y - Size.Y - 16.0 * Ui);
	const FBox2D Whole(Corner - FVector2D(8.0 * Ui, StatHeight + 8.0 * Ui), Corner + FVector2D(Total + 8.0 * Ui, Size.Y + 8.0 * Ui));
	Panel(Whole, PanelColor);
	Panels.Add(Whole);

	// The unit's own numbers, above the buttons.
	FVector2D At(Corner.X, Corner.Y - StatHeight);
	const auto Put = [&](const FString& Text)
	{
		Write(Text, At, 12.0f, TextColor);
		At.X += Measure(Text, 12.0f).X + 24.0 * Ui;
	};
	Put(DelveData::ToString(delve::DisplayName(Unit->spec.id)));
	Put(TEXT("Actions"));
	At.X -= 14.0 * Ui;
	At.X = Pips(At + FVector2D(0.0, 5.0) * Ui, Unit->actionPoints, FMath::Max(Unit->actionPoints, Unit->spec.actionPoints), WarnColor) + 20.0 * Ui;
	Put(TEXT("Move ") + Meters(Unit->movementLeft));
	Put(FString::Printf(TEXT("Health %.0f of %.0f"), Unit->health, Unit->spec.health));
	if (Unit->shield > 0.5)
	{
		Put(FString::Printf(TEXT("Shield %.0f"), Unit->shield));
	}
	if (!Unit->spec.reactions.empty())
	{
		Put(Unit->reactionReady ? TEXT("Reaction ready") : TEXT("Reaction used"));
	}

	int32 Pointed = INDEX_NONE;
	FVector2D PointedAt = FVector2D::ZeroVector;
	for (int32 Place = 0; Place < Count; ++Place)
	{
		const FVector2D Spot = Corner + FVector2D((Size.X + Gap) * Place, 0.0);
		const FBox2D Area(Spot, Spot + Size);
		DrawAction(*Unit, Kit[Place], Place + 1, Area, bReady);
		if (Area.IsInside(Mouse))
		{
			Pointed = Kit[Place];
			PointedAt = FVector2D(Spot.X, Whole.Min.Y - 4.0 * Ui);
		}
	}
	const FVector2D EndCorner = Corner + FVector2D((Size.X + Gap) * Count, 0.0);
	const FBox2D EndArea(EndCorner, EndCorner + FVector2D(EndWidth, Size.Y));
	Panel(EndArea, bReady && EndArea.IsInside(Mouse) ? HotColor : ButtonColor);
	Write(TEXT("End turn"), EndCorner + FVector2D(EndWidth * 0.5, 12.0 * Ui), 11.0f, bReady ? TextColor : DimColor, true);
	Write(TEXT("Enter"), EndCorner + FVector2D(EndWidth * 0.5, 34.0 * Ui), 9.0f, DimColor, true);
	Buttons.Add({EndArea, EndTurn});

	// The hand sits above the kit, with what is left of the deck beside it.
	if (Unit->spec.deck != nullptr)
	{
		const FVector2D CardSize = FVector2D(150.0, 74.0) * Ui;
		const double HandWidth = (CardSize.X + Gap) * FMath::Max(1, Hand.Num());
		const FVector2D HandCorner((Screen.X - HandWidth) * 0.5, Whole.Min.Y - CardSize.Y - 14.0 * Ui);
		const FBox2D HandArea(HandCorner - FVector2D(108.0, 6.0) * Ui, HandCorner + FVector2D(HandWidth + 4.0 * Ui, CardSize.Y + 6.0 * Ui));
		Panel(HandArea, PanelColor);
		Panels.Add(HandArea);
		Write(TEXT("Cards"), HandCorner + FVector2D(-96.0, 4.0) * Ui, 12.0f, TextColor);
		Write(FString::Printf(TEXT("%d in deck"), static_cast<int32>(Unit->drawPile.size())), HandCorner + FVector2D(-96.0, 28.0) * Ui, 9.0f, DimColor);
		Write(FString::Printf(TEXT("%d spent"), static_cast<int32>(delve::SpentCards(*Unit).size())), HandCorner + FVector2D(-96.0, 46.0) * Ui, 9.0f, DimColor);
		for (int32 Place = 0; Place < Hand.Num(); ++Place)
		{
			const FVector2D Spot = HandCorner + FVector2D((CardSize.X + Gap) * Place, 0.0);
			const FBox2D Area(Spot, Spot + CardSize);
			DrawAction(*Unit, Hand[Place], Count + Place + 1, Area, bReady);
			if (Area.IsInside(Mouse))
			{
				Pointed = Hand[Place];
				PointedAt = FVector2D(Spot.X, HandArea.Min.Y - 4.0 * Ui);
			}
		}
	}
	if (Pointed != INDEX_NONE)
	{
		Tooltip(ExplainAction(*Unit, Pointed), PointedAt, true);
	}
}

/** One button of the action bar, or one card in the hand. The number is the key that chooses it. */
void ADelveFightHud::DrawAction(const delve::Unit& Unit, int32 Index, int32 Number, const FBox2D& Area, bool bReady)
{
	const delve::ActionSpec& Action = Unit.spec.actions[static_cast<size_t>(Index)];
	const bool bCard = Action.deckSlot >= 0;
	const bool bUsable = bReady && delve::WhyNotUsable(Unit, static_cast<size_t>(Index)).empty();
	const FLinearColor Resting = !bCard ? ButtonColor : Action.blocked.empty() ? CardColor : BlockedCardColor;
	Panel(Area, Fight->GetSelectedIndex() == Index ? ChosenColor : Area.IsInside(Mouse) && bUsable ? HotColor : Resting);
	if (Number <= 9)
	{
		Write(FString::FromInt(Number), Area.Min + FVector2D(6.0, 4.0) * Ui, 10.0f, DimColor);
	}
	const TArray<FString> Name = Wrap(DelveData::ToString(delve::DisplayName(Action.id)), 10.0f, static_cast<float>(Area.GetSize().X - 26.0 * Ui));
	for (int32 Line = 0; Line < FMath::Min(2, Name.Num()); ++Line)
	{
		Write(Name[Line], Area.Min + FVector2D(20.0, 4.0 + 16.0 * Line) * Ui, 10.0f, bUsable ? TextColor : DimColor);
	}

	const FLinearColor& CostColor = bUsable ? WarnColor : DimColor;
	const FVector2D CostSpot(Area.Min.X + 20.0 * Ui, Area.Max.Y - 21.0 * Ui);
	double CostEnd = CostSpot.X;
	if (Action.cost > 0)
	{
		CostEnd = Pips(CostSpot + FVector2D(0.0, 3.0) * Ui, Action.cost, Action.cost, CostColor);
	}
	else
	{
		Write(TEXT("Free"), CostSpot, 9.0f, CostColor);
		CostEnd += Measure(TEXT("Free"), 9.0f).X;
	}
	if (!Action.blocked.empty())
	{
		Write(TEXT("Can't play"), FVector2D(CostEnd + 10.0 * Ui, CostSpot.Y), 9.0f, BadColor);
	}
	else if (!bCard && Action.usesPerFight > 0)
	{
		const int32 Left = Action.usesPerFight - Unit.usesSpent[static_cast<size_t>(Index)];
		Write(FString::Printf(TEXT("%d left"), Left), FVector2D(CostEnd + 10.0 * Ui, CostSpot.Y), 9.0f, CostColor);
	}
	Buttons.Add({Area, Index});
}

TArray<FString> ADelveFightHud::ExplainAction(const delve::Unit& Unit, int32 Index) const
{
	const float Width = 400.0f * Ui;
	const delve::ActionSpec& Action = Unit.spec.actions[static_cast<size_t>(Index)];
	TArray<FString> Lines = {DelveData::ToString(delve::DisplayName(Action.id))};
	if (Action.blocked.empty())
	{
		Lines.Append(Wrap(DelveData::ToString(delve::DescribeAction(Action)), 11.0f, Width));
	}
	if (Action.deckSlot >= 0 && Unit.spec.deck != nullptr)
	{
		Lines[0] += FString::Printf(TEXT("  (power %.0f)"), Unit.spec.deck->cards[static_cast<size_t>(Action.deckSlot)]->power);
		for (const std::string& Line : delve::DescribeCard(*Unit.spec.deck->cards[static_cast<size_t>(Action.deckSlot)], Unit.spec))
		{
			Lines.Append(Wrap(DelveData::ToString(Line), 11.0f, Width));
		}
	}
	const FString Reason = DelveData::ToString(delve::WhyNotUsable(Unit, static_cast<size_t>(Index)));
	if (!Reason.IsEmpty())
	{
		Lines.Add(TEXT("Not now: ") + Reason);
	}
	return Lines;
}

/** The unit under the mouse, in the upper right corner. */
void ADelveFightHud::DrawUnitDetails()
{
	const delve::CombatState& State = Fight->GetState();
	const delve::Unit* Unit = delve::FindUnit(State, Fight->GetHover().UnitId);
	const FDelveShownUnit* Shown = Unit != nullptr ? Fight->GetPlayback().Find(Unit->id) : nullptr;
	if (Shown == nullptr || !Shown->bOnField)
	{
		return;
	}
	TArray<TPair<FString, FLinearColor>> Lines;
	Lines.Emplace(FString::Printf(TEXT("Health %.0f of %.0f"), FMath::CeilToDouble(Shown->Health), Shown->MaxHealth), TextColor);
	if (Shown->Shield > 0.5)
	{
		Lines.Emplace(FString::Printf(TEXT("Energy shield %.0f"), Shown->Shield), ShieldColor);
	}
	if (Unit->carriedShieldHealth > 0.0)
	{
		Lines.Emplace(FString::Printf(TEXT("Carried shield %.0f"), Unit->carriedShieldHealth), ShieldColor);
	}
	if (Unit->spec.armor > 0.0)
	{
		Lines.Emplace(FString::Printf(TEXT("Armor %.0f off every hit"), FMath::Max(0.0, Unit->spec.armor - Unit->armorLost)), TextColor);
	}
	for (size_t Type = 0; Type < Unit->spec.resist.size(); ++Type)
	{
		const double Resist = Unit->spec.resist[Type];
		if (FMath::Abs(Resist) > 0.001)
		{
			Lines.Emplace(Resist >= 0.999 ? FString::Printf(TEXT("%s: immune"), DamageName(Type))
					: FString::Printf(TEXT("%s: %.0f%% %s"), DamageName(Type), FMath::Abs(Resist) * 100.0, Resist > 0.0 ? TEXT("less") : TEXT("more")),
				Resist > 0.0 ? DimColor : GoodColor);
		}
	}
	if (Unit->spec.deck != nullptr)
	{
		const int32 Held = Fight->GetVisibleActions(*Unit).FilterByPredicate([Unit](int32 Index)
			{ return Unit->spec.actions[static_cast<size_t>(Index)].deckSlot >= 0; }).Num();
		Lines.Emplace(FString::Printf(TEXT("%d cards in hand, %d in the deck"), Held, static_cast<int32>(Unit->drawPile.size())), TextColor);
	}
	for (const std::string& Label : delve::StatusLabels(State, *Unit))
	{
		Lines.Emplace(DelveData::ToString(Label), WarnColor);
	}
	for (const delve::ActionSpec& Action : Unit->spec.actions)
	{
		if (Unit->team != delve::kPartyTeam)
		{
			for (const FString& Line : Wrap(DelveData::ToString(delve::DisplayName(Action.id) + ": " + delve::DescribeAction(Action)), 10.0f, 270.0f * Ui))
			{
				Lines.Emplace(Line, DimColor);
			}
		}
	}

	const double LineHeight = 18.0 * Ui;
	const FVector2D Corner(Screen.X - 312.0 * Ui, 12.0 * Ui);
	Panel(FBox2D(Corner, Corner + FVector2D(300.0 * Ui, 42.0 * Ui + LineHeight * Lines.Num())), PanelColor);
	Write(Shown->Name, Corner + FVector2D(12.0, 6.0) * Ui, 14.0f, Shown->Team == delve::kPartyTeam ? PartyColor : EnemyColor);
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		Write(Lines[Index].Key, Corner + FVector2D(12.0 * Ui, 32.0 * Ui + LineHeight * Index), 10.0f, Lines[Index].Value);
	}
}

/** What a click would do, next to the mouse. */
void ADelveFightHud::DrawPointerInfo()
{
	const FDelveHover& Hover = Fight->GetHover();
	const delve::Unit* Unit = Fight->GetPlayerUnit();
	if (Fight->GetPhase() != EDelveFightPhase::Player || Unit == nullptr || IsMouseOverPanel())
	{
		return;
	}
	TArray<FString> Lines;
	if (!Hover.Reason.IsEmpty())
	{
		Lines.Add(Hover.Reason);
	}
	else if (const delve::ActionSpec* Action = Fight->GetSelectedAction())
	{
		const delve::ActionForecast* Forecast = Fight->GetForecast();
		if (!Hover.bCanClick)
		{
			const delve::Targeting Targeting = delve::TargetingOf(*Action);
			Lines.Add(Targeting == delve::Targeting::Enemy ? TEXT("Choose an enemy") : Targeting == delve::Targeting::Point ? TEXT("Choose a spot") : TEXT("Choose an ally"));
		}
		else if (Forecast != nullptr && Forecast->SampleCount() > 0)
		{
			for (const delve::ForecastOutcome& Outcome : Forecast->Outcomes())
			{
				FString Line = Fight->GetPlayback().NameOf(Outcome.unitId) + TEXT(": ");
				if (Outcome.hurtChance > 0.0)
				{
					Line += FString::Printf(TEXT("%.0f%% to hit, %.1f damage"), Outcome.hurtChance * 100.0, Outcome.averageDamage);
					Line += Outcome.downChance >= 0.005 ? FString::Printf(TEXT(", %.0f%% to go down"), Outcome.downChance * 100.0) : FString();
				}
				else
				{
					Line += FString::Printf(TEXT("+%.0f"), Outcome.averageHelp);
				}
				Lines.Add(Line);
			}
			if (Lines.IsEmpty())
			{
				Lines.Add(TEXT("Click to use"));
			}
		}
	}
	else if (Hover.bCanClick)
	{
		Lines.Add(FString::Printf(TEXT("%s of %s"), *Meters(Hover.MoveMeters), *Meters(Unit->movementLeft)));
		if (!Hover.Warning.IsEmpty())
		{
			Lines.Add(Hover.Warning);
		}
	}
	if (!Lines.IsEmpty())
	{
		Tooltip(Lines, Mouse + FVector2D(20.0, 18.0) * Ui, false);
	}
}

void ADelveFightHud::DrawLog()
{
	const TArray<FString>& Log = Fight->GetPlayback().GetLog();
	const double LineHeight = 16.0 * Ui;
	FVector2D At(20.0 * Ui, Screen.Y - 130.0 * Ui - LineHeight * Log.Num());
	for (const FString& Line : Log)
	{
		Write(Line, At, 9.0f, Line.StartsWith(TEXT(" ")) ? DimColor : TextColor);
		At.Y += LineHeight;
	}
}

void ADelveFightHud::DrawHelp()
{
	const double LineHeight = 17.0 * Ui;
	if (!bShowHelp)
	{
		Write(TEXT("H  help"), FVector2D(24.0, 100.0) * Ui, 9.0f, DimColor);
		return;
	}
	static const TCHAR* Lines[] = {
		TEXT("Click the floor to move. Hold and drag to choose where to look."),
		TEXT("1-9 or click  choose an action or a card, then click a target"),
		TEXT("Right click  put the action away"),
		TEXT("F + click  turn on the spot"),
		TEXT("Enter  end turn          P  let the AI play this turn"),
		TEXT("Space  speed up what is happening"),
		TEXT("WASD  camera     Q E  rotate     Wheel  zoom"),
		TEXT("Shift + N  new run     Shift + G  other enemies     Shift + R  same run again"),
		TEXT("H  hide this"),
	};
	const FVector2D Corner = FVector2D(12.0, 100.0) * Ui;
	double Width = 0.0;
	for (const TCHAR* Line : Lines)
	{
		Width = FMath::Max(Width, Measure(Line, 9.0f).X);
	}
	Panel(FBox2D(Corner, Corner + FVector2D(Width + 24.0 * Ui, LineHeight * UE_ARRAY_COUNT(Lines) + 14.0 * Ui)), PanelColor);
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Lines); ++Index)
	{
		Write(Lines[Index], Corner + FVector2D(12.0 * Ui, 7.0 * Ui + LineHeight * Index), 9.0f, DimColor);
	}
}

void ADelveFightHud::DrawResult()
{
	if (Fight->GetPhase() != EDelveFightPhase::Over)
	{
		return;
	}
	const bool bWon = Fight->WasWon();
	const TArray<FDelveRoundTime>& Times = Fight->GetRoundTimes();
	double Total = 0.0;
	double Choosing = 0.0;
	for (const FDelveRoundTime& Round : Times)
	{
		Total += Round.Total();
		Choosing += Round.PlayerSeconds;
	}
	const int32 Rounds = FMath::Max(1, Times.Num());
	const FVector2D Middle(Screen.X * 0.5, Screen.Y * 0.3);
	const FVector2D Half = FVector2D(260.0, 80.0) * Ui;
	Panel(FBox2D(Middle - Half, Middle + Half), PanelColor);
	const FString Title = FString::Printf(TEXT("%s fight %d"), bWon ? TEXT("Won") : TEXT("Lost"), Fight->GetFightNumber());
	Write(Title, Middle - FVector2D(0.0, 70.0 * Ui), 26.0f, bWon ? GoodColor : BadColor, true);
	Write(FString::Printf(TEXT("%d rounds in %s"), Times.Num(), *Clock(Total)), Middle - FVector2D(0.0, 18.0 * Ui), 13.0f, TextColor, true);
	Write(FString::Printf(TEXT("%s per round, %s of it yours"), *Clock(Total / Rounds), *Clock(Choosing / Rounds)), Middle + FVector2D(0.0, 6.0 * Ui), 13.0f, TextColor, true);
	const int32 Left = Fight->GetFightsUntilRestored();
	const FString After = !bWon ? FString(TEXT("The run ends here"))
		: Fight->WasRestored()  ? FString(TEXT("Restored: health and cards are back"))
		: Left > 0				? FString::Printf(TEXT("Wounds and spent cards stay. Restored after %d more"), Left)
								: FString(TEXT("Wounds and spent cards stay"));
	Write(After, Middle + FVector2D(0.0, 30.0 * Ui), 11.0f, TextColor, true);
	Write(bWon ? TEXT("N  next fight     R  same run again") : TEXT("N  new run     G  other enemies     R  same run again"),
		Middle + FVector2D(0.0, 54.0 * Ui), 11.0f, DimColor, true);
	if (bWon && !Fight->GetOffers().IsEmpty())
	{
		DrawOffers(Middle.Y + Half.Y + 14.0 * Ui);
	}
}

/** Three found cards side by side, below the result. */
void ADelveFightHud::DrawOffers(double Top)
{
	const int32 Count = Fight->GetOffers().Num();
	const int32 Taken = Fight->GetTakenOffer();
	const double Gap = 10.0 * Ui;
	const double Width = FMath::Min(330.0 * Ui, (Screen.X - 40.0 * Ui) / Count - Gap);
	const double LineHeight = 18.0 * Ui;
	const double Left = (Screen.X - (Width + Gap) * Count + Gap) * 0.5;
	const FString Title = Taken == INDEX_NONE ? TEXT("You found cards. Take one with a click or 1 to 3, or leave them") : TEXT("Taken");
	Write(Title, FVector2D(Screen.X * 0.5, Top), 13.0f, TextColor, true);

	TArray<TArray<FString>> Texts;
	int32 MostLines = 0;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		TArray<FString>& Lines = Texts.AddDefaulted_GetRef();
		for (const FString& Line : Fight->DescribeOffer(Index))
		{
			Lines.Append(Wrap(Line, 10.0f, static_cast<float>(Width - 24.0 * Ui)));
		}
		MostLines = FMath::Max(MostLines, Lines.Num());
	}
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FVector2D Corner(Left + (Width + Gap) * Index, Top + 28.0 * Ui);
		const FBox2D Area(Corner, Corner + FVector2D(Width, 44.0 * Ui + LineHeight * MostLines));
		const bool bCanTake = Taken == INDEX_NONE;
		Panel(Area, Taken == Index ? ChosenColor : bCanTake && Area.IsInside(Mouse) ? HotColor : CardColor);
		const FLinearColor& NameColor = bCanTake || Taken == Index ? WarnColor : DimColor;
		const TArray<FString> Name = Wrap(DelveData::ToString(delve::DisplayName(Fight->GetOffers()[Index].card->id)), 12.0f, static_cast<float>(Width - 24.0 * Ui));
		Write(Name.IsEmpty() ? FString() : Name[0] + (Name.Num() > 1 ? TEXT("...") : TEXT("")), Corner + FVector2D(12.0, 8.0) * Ui, 12.0f, NameColor);
		for (int32 Line = 0; Line < Texts[Index].Num(); ++Line)
		{
			const bool bAsleep = Texts[Index][Line].StartsWith(TEXT("Asleep"));
			Write(Texts[Index][Line], Corner + FVector2D(12.0 * Ui, 34.0 * Ui + LineHeight * Line), 10.0f, bAsleep ? DimColor : TextColor);
		}
		if (bCanTake)
		{
			Panels.Add(Area);
			Buttons.Add({Area, FirstOffer + Index});
		}
	}
}
