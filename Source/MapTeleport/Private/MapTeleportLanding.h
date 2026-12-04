#pragma once

#include "CoreMinimal.h"

class ACharacter;
class UWorld;

namespace FMapTeleportLanding
{
	bool IsInsidePlayableWorldXY(double X, double Y);

	double EstimateHoldZ(UWorld* World, const FVector2D& NormalizedPos);

	bool HasSolidFloorBelow(UWorld* World, const ACharacter* Character, double X, double Y, double FromZ, double ToZ);

	bool FindSafeLanding(
		UWorld* World,
		const ACharacter* Character,
		double TargetX,
		double TargetY,
		FVector& OutStandCenter,
		FVector& OutFeetLocation);
}
