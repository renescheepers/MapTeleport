#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "FGActorRepresentation.h"
#include "MapTeleportTypes.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MapTeleportSubsystem.generated.h"

class AFGCharacterBase;
class AFGCharacterPlayer;
class AFGPlayerController;
class UFGMapWidget;
class UMapTeleportRCO;

#if !UE_SERVER
class FMapTeleportInputProcessor;
class SMapTeleportOverlay;
#endif

UCLASS()
class MAPTELEPORT_API UMapTeleportSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	void HandleServerTeleportRequest(
		AFGPlayerController* PC,
		UMapTeleportRCO* RCO,
		int32 RequestId,
		const FVector2D& NormalizedMapPos);

	void HandleServerTeleportBackRequest(
		AFGPlayerController* PC,
		UMapTeleportRCO* RCO,
		int32 RequestId);

	void HandleServerClientStreamingComplete(
		AFGPlayerController* PC,
		int32 RequestId);

	bool ShouldSuppressFallDamage(AFGCharacterBase* Character) const;

#if !UE_SERVER
	void HandleMapOpened(UFGMapWidget* MapWidget);
	void HandleMapClosed(UFGMapWidget* MapWidget);
	bool TryHandleMapClick(const FVector2D& ScreenSpacePos);
	void HandleClientTeleportHold(int32 RequestId, const FVector& HoldLocation);
	void HandleClientTeleportFinished(int32 RequestId, EMapTeleportResult Result, const FVector& FinalLocation);
	bool IsMapOpen() const;
#endif

private:
	struct FServerTeleportJob
	{
		TWeakObjectPtr<UMapTeleportRCO> RCO;
		TWeakObjectPtr<AFGPlayerController> PC;
		TWeakObjectPtr<AFGCharacterPlayer> Character;
		TWeakObjectPtr<UFGActorRepresentation> PlayerRepresentation;
		FVector2D NormalizedMapPos = FVector2D::ZeroVector;
		FVector TargetWorldXY = FVector::ZeroVector;
		FVector ExactTargetLocation = FVector::ZeroVector;
		FRotator TargetRotation = FRotator::ZeroRotator;
		FVector HoldLocation = FVector::ZeroVector;
		FVector OriginLocation = FVector::ZeroVector;
		FRotator OriginRotation = FRotator::ZeroRotator;
		int32 RequestId = 0;
		double StartedAt = 0.0;
		double BothReadyAt = 0.0;
		EFogOfWarRevealType SavedFogRevealType = EFogOfWarRevealType::FOWRT_Dynamic;
		float SavedFogRevealRadius = 0.0f;
		uint8 OriginalFogByte = 0;
		bool bIsBackTeleport = false;
		bool bHeightCheckedUpfront = false;
		bool bFogRevealSuppressed = false;
		bool bClientStreamingReady = false;
	};

	struct FPreviousTeleportLocation
	{
		TWeakObjectPtr<UWorld> World;
		FVector Location = FVector::ZeroVector;
		FRotator Rotation = FRotator::ZeroRotator;
	};

	struct FPostLandingGuard
	{
		TWeakObjectPtr<AFGPlayerController> PC;
		TWeakObjectPtr<AFGCharacterPlayer> Character;
		FVector LandedStandCenter = FVector::ZeroVector;
		FVector LandedFeet = FVector::ZeroVector;
		FVector OriginLocation = FVector::ZeroVector;
		FRotator OriginRotation = FRotator::ZeroRotator;
		double ExpiresAt = 0.0;
		int32 RescueAttempts = 0;
	};

	bool Tick(float DeltaTime);
	void TickServerJobs(double Now);
	void TickPostLandingGuards(double Now);
	void InstallFallDamageHook();
	void SuppressFogOfWarForJob(UWorld* World, FServerTeleportJob& Job);
	void RestoreFogOfWarForJob(const FServerTeleportJob& Job);
	void FinishServerJobWithRollback(FServerTeleportJob& Job, EMapTeleportResult Result);

	TMap<TWeakObjectPtr<AFGPlayerController>, FServerTeleportJob> ActiveServerJobs;
	TMap<TWeakObjectPtr<AFGPlayerController>, FPreviousTeleportLocation> PreviousLocations;
	TMap<TWeakObjectPtr<AFGCharacterPlayer>, FPostLandingGuard> PostLandingGuards;
	TMap<TWeakObjectPtr<AFGPlayerController>, double> LastTeleportRequestTime;
	FTSTicker::FDelegateHandle TickerHandle;
	FDelegateHandle FallDamageHookHandle;

#if !UE_SERVER
	struct FClientPendingTeleport
	{
		int32 RequestId = 0;
		FVector HoldLocation = FVector::ZeroVector;
		double SentAt = 0.0;
		double HoldStartedAt = 0.0;
		double StreamReadyAt = 0.0;
		bool bActive = false;
		bool bHolding = false;
		bool bStreamingNotified = false;
		bool bMoveInputIgnored = false;
	};

	void InstallMapHooks();
	void RegisterInputProcessor();
	void UnregisterInputProcessor();
	void ShowOverlayForWorld(UWorld* World);
	void RemoveOverlayFromViewport();
	void UpdateOverlayState();
	void UpdateOverlayPlacement();
	void SetTransientStatus(const FText& Message, const FLinearColor& AccentColor, double DurationSeconds);
	void TickClientState(double Now);
	void RestoreClientInputState(AFGPlayerController* PC);
	void RequestMapTeleport(UWorld* World, const FVector2D& NormalizedMapPos);
	void RequestTeleportBack();

	TWeakObjectPtr<UFGMapWidget> ActiveMapWidget;
	TWeakObjectPtr<UWorld> OverlayWorld;
	TWeakObjectPtr<UWorld> PreviousLocationWorld;
	TSharedPtr<SMapTeleportOverlay> ActiveOverlay;
	TSharedPtr<FMapTeleportInputProcessor> InputProcessor;
	FClientPendingTeleport ClientPending;
	FText TransientStatusText;
	FLinearColor TransientStatusColor = FLinearColor::White;
	double TransientStatusExpiresAt = 0.0;
	int32 NextClientRequestId = 0;
	bool bHasPreviousLocation = false;
	bool bMapHooksInstalled = false;
#endif
};
