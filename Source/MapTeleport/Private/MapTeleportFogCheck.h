#pragma once

#include "CoreMinimal.h"

class UWorld;

namespace FMapTeleportFogCheck
{
	bool SampleFogOfWarByte(
		UWorld* World,
		const FVector2D& NormalizedPos,
		uint8& OutFogByte,
		const FVector* KnownExploredWorldPos = nullptr);

	bool SampleMapHeightByte(
		UWorld* World,
		const FVector2D& NormalizedPos,
		uint8& OutHeightByte);

	bool EstimateGroundZ(
		UWorld* World,
		const FVector2D& NormalizedPos,
		double& OutGroundZ);

	uint8 WorldZToFogByte(double WorldZ);

	bool IsNormalizedLocationExplored(
		UWorld* World,
		const FVector2D& NormalizedPos,
		const FVector* KnownExploredWorldPos = nullptr,
		bool* OutUsedHeightCheck = nullptr);
}
