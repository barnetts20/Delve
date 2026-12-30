#pragma once

#include "CoreMinimal.h"
#include "DelveCore/Vec3.h"

// The one place where rules space (meters) becomes Unreal space (centimeters).
namespace DelveUnits
{
	inline constexpr double CentimetersPerMeter = 100.0;

	inline FVector ToUnreal(const delve::Vec3& Meters)
	{
		return FVector(Meters.x, Meters.y, Meters.z) * CentimetersPerMeter;
	}

	inline delve::Vec3 ToRules(const FVector& Centimeters)
	{
		const FVector Meters = Centimeters / CentimetersPerMeter;
		return {Meters.X, Meters.Y, Meters.Z};
	}
}
