#pragma once

#include "CoreMinimal.h"

class UWorld;

namespace FMapTeleportFogCheck
{
	bool IsNormalizedLocationExplored(
		UWorld* World,
		const FVector2D& NormalizedPos,
		const FVector* KnownExploredWorldPos = nullptr);
}
