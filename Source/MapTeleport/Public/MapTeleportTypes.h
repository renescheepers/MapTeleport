#pragma once

#include "CoreMinimal.h"
#include "MapTeleportTypes.generated.h"

UENUM()
enum class EMapTeleportResult : uint8
{
	Ok,
	Unexplored,
	NotAllowedNow,
	InVehicle,
	Busy,
	BadTarget,
	NoSafeLanding,
	NoPreviousLocation,
	ServerMissingMod
};
