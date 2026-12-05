#pragma once

#include "CoreMinimal.h"
#include "FGRemoteCallObject.h"
#include "MapTeleportTypes.h"
#include "MapTeleportRCO.generated.h"

UCLASS()
class MAPTELEPORT_API UMapTeleportRCO : public UFGRemoteCallObject
{
	GENERATED_BODY()

public:
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	UFUNCTION(Server, Reliable, WithValidation)
	void Server_RequestMapTeleport(int32 RequestId, FVector2D NormalizedMapPos);

	UFUNCTION(Server, Reliable, WithValidation)
	void Server_RequestTeleportBack(int32 RequestId);

	UFUNCTION(Client, Reliable)
	void Client_TeleportHold(int32 RequestId, FVector HoldLocation);

	UFUNCTION(Server, Reliable, WithValidation)
	void Server_NotifyStreamingComplete(int32 RequestId);

	UFUNCTION(Client, Reliable)
	void Client_TeleportFinished(int32 RequestId, EMapTeleportResult Result, FVector FinalLocation);

private:
	// Required so UE replicates this RCO to clients.
	UPROPERTY(Replicated)
	bool bForceNetField = false;
};
