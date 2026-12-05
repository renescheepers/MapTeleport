#include "MapTeleportRCO.h"

#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "FGPlayerController.h"
#include "MapTeleportSubsystem.h"
#include "Net/UnrealNetwork.h"

void UMapTeleportRCO::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UMapTeleportRCO, bForceNetField);
}

bool UMapTeleportRCO::Server_RequestMapTeleport_Validate(int32 RequestId, FVector2D NormalizedMapPos)
{
	return RequestId > 0
		&& !NormalizedMapPos.ContainsNaN()
		&& NormalizedMapPos.X >= 0.0 && NormalizedMapPos.X <= 1.0
		&& NormalizedMapPos.Y >= 0.0 && NormalizedMapPos.Y <= 1.0;
}

void UMapTeleportRCO::Server_RequestMapTeleport_Implementation(int32 RequestId, FVector2D NormalizedMapPos)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UMapTeleportSubsystem* Subsystem = GI->GetSubsystem<UMapTeleportSubsystem>())
		{
			Subsystem->HandleServerTeleportRequest(GetOwnerPlayerController(), this, RequestId, NormalizedMapPos);
		}
	}
}

bool UMapTeleportRCO::Server_RequestTeleportBack_Validate(int32 RequestId)
{
	return RequestId > 0;
}

void UMapTeleportRCO::Server_RequestTeleportBack_Implementation(int32 RequestId)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UMapTeleportSubsystem* Subsystem = GI->GetSubsystem<UMapTeleportSubsystem>())
		{
			Subsystem->HandleServerTeleportBackRequest(GetOwnerPlayerController(), this, RequestId);
		}
	}
}

void UMapTeleportRCO::Client_TeleportHold_Implementation(int32 RequestId, FVector HoldLocation)
{
#if !UE_SERVER
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UMapTeleportSubsystem* Subsystem = GI->GetSubsystem<UMapTeleportSubsystem>())
		{
			Subsystem->HandleClientTeleportHold(RequestId, HoldLocation);
		}
	}
#endif
}

bool UMapTeleportRCO::Server_NotifyStreamingComplete_Validate(int32 RequestId)
{
	return RequestId > 0;
}

void UMapTeleportRCO::Server_NotifyStreamingComplete_Implementation(int32 RequestId)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UMapTeleportSubsystem* Subsystem = GI->GetSubsystem<UMapTeleportSubsystem>())
		{
			Subsystem->HandleServerClientStreamingComplete(GetOwnerPlayerController(), RequestId);
		}
	}
}

void UMapTeleportRCO::Client_TeleportFinished_Implementation(int32 RequestId, EMapTeleportResult Result, FVector FinalLocation)
{
#if !UE_SERVER
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	if (UGameInstance* GI = World->GetGameInstance())
	{
		if (UMapTeleportSubsystem* Subsystem = GI->GetSubsystem<UMapTeleportSubsystem>())
		{
			Subsystem->HandleClientTeleportFinished(RequestId, Result, FinalLocation);
		}
	}
#endif
}
