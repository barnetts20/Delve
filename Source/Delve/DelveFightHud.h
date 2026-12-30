#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "GameFramework/HUD.h"

#include "DelveFightHud.generated.h"

class ADelveFight;
class UFont;
struct FDelveShownUnit;

namespace delve
{
struct Unit;
}

/** Draws the interface of a playable fight. Everything it shows comes from the fight; it decides nothing. */
UCLASS()
class DELVE_API ADelveFightHud : public AHUD
{
	GENERATED_BODY()

public:
	ADelveFightHud();

	virtual void DrawHUD() override;

	void SetFight(ADelveFight* InFight) { Fight = InFight; }

	/** Handles a click on the interface. False when the click was meant for the world behind it. */
	bool Click();

	/** True while the mouse is over a part of the interface. */
	bool IsMouseOverPanel() const;

	void ToggleHelp() { bShowHelp = !bShowHelp; }

private:
	struct FButton
	{
		FBox2D Area;
		int32 Action = INDEX_NONE; // an action's index, or EndTurn
	};
	static constexpr int32 EndTurn = -2;
	static constexpr int32 FirstOffer = 1000; // then one for each found card

	bool ReadMouse(FVector2D& OutMouse) const;
	void Panel(const FBox2D& Area, const FLinearColor& Color);
	void Bar(const FBox2D& Area, double Share, const FLinearColor& Color);
	double Pips(const FVector2D& At, int32 Filled, int32 Total, const FLinearColor& Color);
	FSlateFontInfo FontOf(float Size) const;
	FVector2D Measure(const FString& Text, float Size) const;
	void Write(const FString& Text, const FVector2D& At, float Size, const FLinearColor& Color, bool bCenter = false);
	TArray<FString> Wrap(const FString& Text, float Size, float Width) const;
	void Tooltip(const TArray<FString>& Lines, const FVector2D& At, bool bAbove);

	void DrawUnitLabels();
	void DrawFloatingTexts();
	void DrawRoundInfo();
	void DrawTurnOrder();
	void DrawActionBar();
	void DrawAction(const delve::Unit& Unit, int32 Index, int32 Number, const FBox2D& Area, bool bReady);
	TArray<FString> ExplainAction(const delve::Unit& Unit, int32 Index) const;
	void DrawUnitDetails();
	void DrawPointerInfo();
	void DrawLog();
	void DrawHelp();
	void DrawResult();
	void DrawOffers(double Top);

	UPROPERTY()
	TObjectPtr<UFont> TextFont;

	TWeakObjectPtr<ADelveFight> Fight;
	TArray<FButton> Buttons;
	TArray<FBox2D> Panels;
	float Ui = 1.0f; // everything is laid out for a 1080 pixel high screen, then scaled
	FVector2D Screen = FVector2D::ZeroVector;
	FVector2D Mouse = FVector2D::ZeroVector;
	bool bShowHelp = true;
};
