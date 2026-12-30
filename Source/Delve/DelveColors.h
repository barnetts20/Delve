#pragma once

#include "CoreMinimal.h"

namespace DelveColors
{
	// A color as it should look on the screen, from 0 to 1. The interface is drawn in linear light, so it has to be converted first.
	inline FLinearColor Screen(float Red, float Green, float Blue, float Alpha = 1.0f)
	{
		FLinearColor Color = FLinearColor::FromSRGBColor(FLinearColor(Red, Green, Blue).ToFColor(false));
		Color.A = Alpha;
		return Color;
	}
}
