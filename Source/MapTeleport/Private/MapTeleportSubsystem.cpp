#include "MapTeleportSubsystem.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "FGActorRepresentation.h"
#include "FGActorRepresentationManager.h"
#include "FGCharacterBase.h"
#include "FGCharacterMovementComponent.h"
#include "FGCharacterPlayer.h"
#include "FGMapFunctionLibrary.h"
#include "FGMapManager.h"
#include "FGMinimapCaptureActor.h"
#include "FGPlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "MapTeleportFogCheck.h"
#include "MapTeleportLanding.h"
#include "MapTeleportModule.h"
#include "MapTeleportRCO.h"
#include "Patching/NativeHookManager.h"
#include "Registry/RemoteCallObjectRegistry.h"

#if !UE_SERVER
#include "Blueprint/WidgetTree.h"
#include "Components/Image.h"
#include "Components/PanelWidget.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Layout/WidgetPath.h"
#include "MapTeleportInputProcessor.h"
#include "SMapTeleportOverlay.h"
#include "UI/FGMapObjectWidget.h"
#include "UI/FGMapWidget.h"
#endif

namespace
{
	constexpr double TeleportCooldownSeconds = 0.75;
	constexpr double ServerSettleSeconds = 0.5;
	constexpr double NoFloorAfterSettleTimeoutSeconds = 4.0;
	constexpr double ServerMaxHoldSeconds = 20.0;
	constexpr double ClientFloorCheckGraceSeconds = 3.0;
	constexpr double ClientRequestTimeoutSeconds = 25.0;
	constexpr double PostLandingGuardSeconds = 3.0;
	constexpr double FallThroughThresholdCm = 500.0;
	constexpr int32 MaxWatchdogRescues = 2;

	TWeakObjectPtr<UMapTeleportSubsystem> GMapTeleportHookSubsystem;

	// Exposes protected AFGPlayerController UFUNCTIONs cleanly via member pointers.
	struct FPlayerControllerProtectedAccess : public AFGPlayerController
	{
		static bool CallIsLevelStreamingComplete(const AFGPlayerController* PC)
		{
			if (!PC)
			{
				return false;
			}
			const auto Fn = &FPlayerControllerProtectedAccess::IsLevelStreamingComplete;
			return (PC->*Fn)();
		}

#if !UE_SERVER
		static void CallToggleMap(AFGPlayerController* PC)
		{
			if (!PC)
			{
				return;
			}
			const auto Fn = &FPlayerControllerProtectedAccess::ToggleMap;
			(PC->*Fn)();
		}
#endif
	};

	// Exposes protected UFGActorRepresentation Fog of War fields via member pointers.
	struct FActorRepresentationProtectedAccess : public UFGActorRepresentation
	{
		static void GetFogReveal(const UFGActorRepresentation* Rep, EFogOfWarRevealType& OutType, float& OutRadius)
		{
			if (Rep)
			{
				OutType = Rep->*(&FActorRepresentationProtectedAccess::mFogOfWarRevealType);
				OutRadius = Rep->*(&FActorRepresentationProtectedAccess::mFogOfWarRevealRadius);
			}
		}

		static void SetFogReveal(UFGActorRepresentation* Rep, EFogOfWarRevealType Type, float Radius)
		{
			if (Rep)
			{
				Rep->*(&FActorRepresentationProtectedAccess::mFogOfWarRevealType) = Type;
				Rep->*(&FActorRepresentationProtectedAccess::mFogOfWarRevealRadius) = Radius;
			}
		}
	};

#if !UE_SERVER
	const FLinearColor ColorHintOrange = FLinearColor::FromSRGBColor(FColor(229, 147, 68, 255));
	const FLinearColor ColorStatusInfo = FLinearColor::FromSRGBColor(FColor(86, 178, 232, 255));
	const FLinearColor ColorStatusWarn = FLinearColor::FromSRGBColor(FColor(232, 176, 68, 255));
	const FLinearColor ColorStatusError = FLinearColor::FromSRGBColor(FColor(220, 82, 76, 255));

	// Exposes protected UFGMapWidget virtuals for SML's RegisterHookFunction.
	struct FMapWidgetProtectedAccess : public UFGMapWidget
	{
		using UFGMapWidget::NativeConstruct;
		using UFGMapWidget::NativeDestruct;
	};

	struct FMapObjectWidgetAccess : public UFGMapObjectWidget
	{
		UFGActorRepresentation* GetRepresentation() const { return mActorRepresentation; }
	};

	void (*GOriginalMapNativeConstruct)(UFGMapWidget*) = nullptr;
	void (*GOriginalMapNativeDestruct)(UFGMapWidget*) = nullptr;

	void Hook_MapNativeConstruct(UFGMapWidget* MapWidget)
	{
		if (GOriginalMapNativeConstruct)
		{
			GOriginalMapNativeConstruct(MapWidget);
		}
		if (GMapTeleportHookSubsystem.IsValid())
		{
			GMapTeleportHookSubsystem->HandleMapOpened(MapWidget);
		}
	}

	void Hook_MapNativeDestruct(UFGMapWidget* MapWidget)
	{
		if (GOriginalMapNativeDestruct)
		{
			GOriginalMapNativeDestruct(MapWidget);
		}
		if (GMapTeleportHookSubsystem.IsValid())
		{
			GMapTeleportHookSubsystem->HandleMapClosed(MapWidget);
		}
	}

	void CollectWidgetsRecursive(UWidget* Root, TSet<UWidget*>& Visited, TArray<UWidget*>& OutWidgets)
	{
		if (!Root || Visited.Contains(Root))
		{
			return;
		}

		Visited.Add(Root);
		OutWidgets.Add(Root);

		if (const UUserWidget* UserWidget = Cast<UUserWidget>(Root))
		{
			if (UserWidget->WidgetTree)
			{
				UserWidget->WidgetTree->ForEachWidget([&Visited, &OutWidgets](UWidget* Child)
				{
					if (Child && !Visited.Contains(Child))
					{
						CollectWidgetsRecursive(Child, Visited, OutWidgets);
					}
				});
			}
		}
		else if (const UPanelWidget* Panel = Cast<UPanelWidget>(Root))
		{
			for (int32 i = 0; i < Panel->GetChildrenCount(); ++i)
			{
				CollectWidgetsRecursive(Panel->GetChildAt(i), Visited, OutWidgets);
			}
		}
	}

	void CollectAllWidgets(UWidget* Root, TArray<UWidget*>& OutWidgets)
	{
		TSet<UWidget*> Visited;
		CollectWidgetsRecursive(Root, Visited, OutWidgets);
	}

	bool IsWidgetVisibleOnScreen(const UWidget* Widget)
	{
		if (!Widget)
		{
			return false;
		}

		for (const UWidget* Cur = Widget; Cur != nullptr; Cur = Cur->GetParent())
		{
			const ESlateVisibility Vis = Cur->GetVisibility();
			if (Vis == ESlateVisibility::Collapsed || Vis == ESlateVisibility::Hidden)
			{
				return false;
			}
		}
		return true;
	}

	bool IsClickBlockedByUiMenu(UFGMapWidget* MapWidget, const FVector2D& ScreenSpacePos)
	{
		if (FSlateApplication::IsInitialized())
		{
			const FWidgetPath Path = FSlateApplication::Get().LocateWindowUnderMouse(
				ScreenSpacePos,
				FSlateApplication::Get().GetInteractiveTopLevelWindows(),
				false);

			for (int32 i = 0; i < Path.Widgets.Num(); ++i)
			{
				const FString TypeStr = Path.Widgets[i].Widget->GetTypeAsString();
				if (TypeStr == TEXT("SEditableTextBox")
					|| TypeStr == TEXT("SEditableText")
					|| TypeStr == TEXT("SCheckBox")
					|| TypeStr == TEXT("SSlider")
					|| TypeStr == TEXT("SScrollBar")
					|| TypeStr == TEXT("SMapTeleportOverlay")
					|| TypeStr == TEXT("SMapItemFinderOverlay"))
				{
					return true;
				}
			}
		}

		TArray<UWidget*> AllWidgets;
		CollectAllWidgets(MapWidget, AllWidgets);
		for (UWidget* Widget : AllWidgets)
		{
			if (!Widget || Widget == MapWidget || !IsWidgetVisibleOnScreen(Widget))
			{
				continue;
			}

			const FString Name = Widget->GetName();
			const bool bIsMenuWidget = Name.Contains(TEXT("MapMenu"))
				|| Name.Contains(TEXT("StampMenu"))
				|| Name.Contains(TEXT("MarkerEdit"))
				|| Name.Contains(TEXT("FilterMenu"))
				|| Name.Contains(TEXT("BottomBar"))
				|| Name.Contains(TEXT("ShowHide"));

			if (bIsMenuWidget && Widget->GetCachedGeometry().IsUnderLocation(ScreenSpacePos))
			{
				return true;
			}
		}

		return false;
	}

	UWidget* ResolveMapSurfaceWidget(UFGMapWidget* MapWidget, UWorld* World)
	{
		if (!MapWidget || !World)
		{
			return nullptr;
		}

		AFGMinimapCaptureActor* Capture = UFGMapFunctionLibrary::GetMinimapCaptureActor(World);
		AFGMapManager* MapManager = AFGMapManager::Get(World);
		UTexture2D* FogTex = MapManager ? MapManager->GetFogOfWarTexture() : nullptr;

		TArray<UWidget*> AllWidgets;
		CollectAllWidgets(MapWidget, AllWidgets);

		// Method 1: Verify exact [0..1] map container against live UFGMapObjectWidget screen placement.
		if (Capture)
		{
			for (UWidget* Widget : AllWidgets)
			{
				UFGMapObjectWidget* MapObj = Cast<UFGMapObjectWidget>(Widget);
				if (!MapObj || !IsWidgetVisibleOnScreen(MapObj))
				{
					continue;
				}

				const UFGActorRepresentation* Rep = static_cast<FMapObjectWidgetAccess*>(MapObj)->GetRepresentation();
				if (!Rep)
				{
					continue;
				}

				const FVector2D ExpectedNorm = UFGMapFunctionLibrary::GetNormalizedPosition(Capture, Rep->GetActorLocation());
				if (ExpectedNorm.ContainsNaN()
					|| ExpectedNorm.X < 0.02 || ExpectedNorm.X > 0.98
					|| ExpectedNorm.Y < 0.02 || ExpectedNorm.Y > 0.98)
				{
					continue;
				}

				const FGeometry& ObjGeom = MapObj->GetCachedGeometry();
				const FVector2D ObjCenterAbs = ObjGeom.GetAbsolutePositionAtCoordinates(FVector2D(0.5, 0.5));

				UWidget* Ancestor = MapObj->GetParent();
				for (int32 Depth = 0; Depth < 4 && Ancestor; ++Depth, Ancestor = Ancestor->GetParent())
				{
					const FGeometry& AncGeom = Ancestor->GetCachedGeometry();
					const FVector2D LocalSize = AncGeom.GetLocalSize();
					if (LocalSize.X < 64.0 || LocalSize.Y < 64.0)
					{
						continue;
					}

					const double Aspect = LocalSize.X / LocalSize.Y;
					if (Aspect < 0.85 || Aspect > 1.15)
					{
						continue;
					}

					const FVector2D LocalPos = AncGeom.AbsoluteToLocal(ObjCenterAbs);
					const FVector2D ComputedNorm(LocalPos.X / LocalSize.X, LocalPos.Y / LocalSize.Y);
					if (FVector2D::Distance(ComputedNorm, ExpectedNorm) < 0.04)
					{
						return Ancestor;
					}
				}
			}
		}

		// Method 2: Fallback to a square UImage displaying the Fog of War texture or named as the map image.
		UWidget* BestNamedCandidate = nullptr;
		double BestArea = 0.0;

		for (UWidget* Widget : AllWidgets)
		{
			if (!Widget || !IsWidgetVisibleOnScreen(Widget))
			{
				continue;
			}

			const FVector2D LocalSize = Widget->GetCachedGeometry().GetLocalSize();
			if (LocalSize.X < 200.0 || LocalSize.Y < 200.0)
			{
				continue;
			}

			const double Aspect = LocalSize.X / LocalSize.Y;
			if (Aspect < 0.85 || Aspect > 1.15)
			{
				continue;
			}

			if (const UImage* Img = Cast<UImage>(Widget))
			{
				if (FogTex && Img->GetBrush().GetResourceObject() == FogTex)
				{
					return Widget;
				}
			}

			const FString Name = Widget->GetName();
			if (Name.Contains(TEXT("MapImage")) || Name.Contains(TEXT("FogOfWar")) || Name.Contains(TEXT("MapContainer")))
			{
				const double Area = LocalSize.X * LocalSize.Y;
				if (Area > BestArea)
				{
					BestArea = Area;
					BestNamedCandidate = Widget;
				}
			}
		}

		return BestNamedCandidate;
	}

	FText ResultToMessage(EMapTeleportResult Result)
	{
		switch (Result)
		{
		case EMapTeleportResult::Unexplored:
			return FText::FromString(TEXT("Area not explored yet"));
		case EMapTeleportResult::InVehicle:
			return FText::FromString(TEXT("Exit vehicle before teleporting"));
		case EMapTeleportResult::NotAllowedNow:
			return FText::FromString(TEXT("Cannot teleport right now"));
		case EMapTeleportResult::Busy:
			return FText::FromString(TEXT("Teleport already in progress"));
		case EMapTeleportResult::BadTarget:
			return FText::FromString(TEXT("Target is outside the playable map"));
		case EMapTeleportResult::NoSafeLanding:
			return FText::FromString(TEXT("No safe landing spot found — returned to start"));
		case EMapTeleportResult::NoPreviousLocation:
			return FText::FromString(TEXT("No previous teleport location"));
		case EMapTeleportResult::ServerMissingMod:
			return FText::FromString(TEXT("Server does not have MapTeleport installed"));
		default:
			return FText::GetEmpty();
		}
	}
#endif
}

void UMapTeleportSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	GMapTeleportHookSubsystem = this;

	Collection.InitializeDependency<URemoteCallObjectRegistry>();
	if (UGameInstance* GI = GetGameInstance())
	{
		if (URemoteCallObjectRegistry* RCORegistry = GI->GetSubsystem<URemoteCallObjectRegistry>())
		{
			RCORegistry->RegisterRemoteCallObject(UMapTeleportRCO::StaticClass());
		}
	}

	InstallFallDamageHook();

#if !UE_SERVER
	if (!IsRunningDedicatedServer())
	{
		InstallMapHooks();
		RegisterInputProcessor();
	}
#endif

	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UMapTeleportSubsystem::Tick));
}

void UMapTeleportSubsystem::Deinitialize()
{
	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}

	if (FallDamageHookHandle.IsValid())
	{
		UNSUBSCRIBE_METHOD(AFGCharacterBase::CheckFallDamage, FallDamageHookHandle);
		FallDamageHookHandle.Reset();
	}

	ActiveServerJobs.Empty();
	PreviousLocations.Empty();
	PostLandingGuards.Empty();
	LastTeleportRequestTime.Empty();

#if !UE_SERVER
	UnregisterInputProcessor();
	RemoveOverlayFromViewport();
	ActiveMapWidget.Reset();
	PreviousLocationWorld.Reset();
	bHasPreviousLocation = false;
#endif

	if (GMapTeleportHookSubsystem.Get() == this)
	{
		GMapTeleportHookSubsystem.Reset();
	}

	Super::Deinitialize();
}

void UMapTeleportSubsystem::InstallFallDamageHook()
{
	if (FallDamageHookHandle.IsValid())
	{
		return;
	}

	FallDamageHookHandle = SUBSCRIBE_METHOD(AFGCharacterBase::CheckFallDamage,
		[](auto& Scope, AFGCharacterBase* Character, float ZSpeed)
		{
			if (GMapTeleportHookSubsystem.IsValid() && Character && Character->HasAuthority())
			{
				if (GMapTeleportHookSubsystem->ShouldSuppressFallDamage(Character))
				{
					Scope.Cancel();
				}
			}
		});
}

void UMapTeleportSubsystem::SuppressFogOfWarForJob(UWorld* World, FServerTeleportJob& Job)
{
	AFGCharacterPlayer* Character = Job.Character.Get();
	if (!World || !Character)
	{
		return;
	}

	if (AFGActorRepresentationManager* RepManager = AFGActorRepresentationManager::Get(World))
	{
		if (UFGActorRepresentation* Rep = RepManager->FindActorRepresentation(Character))
		{
			EFogOfWarRevealType PrevType = EFogOfWarRevealType::FOWRT_Dynamic;
			float PrevRadius = 0.0f;
			FActorRepresentationProtectedAccess::GetFogReveal(Rep, PrevType, PrevRadius);

			Job.PlayerRepresentation = Rep;
			Job.SavedFogRevealType = PrevType;
			Job.SavedFogRevealRadius = PrevRadius;
			Job.bFogRevealSuppressed = true;

			FActorRepresentationProtectedAccess::SetFogReveal(Rep, EFogOfWarRevealType::FOWRT_None, 0.0f);
			RepManager->UpdateRepresentation(Rep);
		}
	}
}

void UMapTeleportSubsystem::RestoreFogOfWarForJob(const FServerTeleportJob& Job)
{
	if (!Job.bFogRevealSuppressed)
	{
		return;
	}

	UFGActorRepresentation* Rep = Job.PlayerRepresentation.Get();
	if (!Rep)
	{
		return;
	}

	FActorRepresentationProtectedAccess::SetFogReveal(Rep, Job.SavedFogRevealType, Job.SavedFogRevealRadius);

	if (AFGActorRepresentationManager* RepManager = Rep->GetActorRepresentationManager())
	{
		RepManager->UpdateRepresentation(Rep);
	}
	else if (AFGCharacterPlayer* Character = Job.Character.Get())
	{
		if (AFGActorRepresentationManager* WorldRepMgr = AFGActorRepresentationManager::Get(Character->GetWorld()))
		{
			WorldRepMgr->UpdateRepresentation(Rep);
		}
	}
}

bool UMapTeleportSubsystem::ShouldSuppressFallDamage(AFGCharacterBase* Character) const
{
	AFGCharacterPlayer* Player = Cast<AFGCharacterPlayer>(Character);
	if (!Player)
	{
		return false;
	}

	for (const TPair<TWeakObjectPtr<AFGPlayerController>, FServerTeleportJob>& Pair : ActiveServerJobs)
	{
		if (Pair.Value.Character.Get() == Player)
		{
			return true;
		}
	}

	if (const FPostLandingGuard* Guard = PostLandingGuards.Find(Player))
	{
		return FPlatformTime::Seconds() < Guard->ExpiresAt;
	}

	return false;
}

void UMapTeleportSubsystem::HandleServerTeleportRequest(
	AFGPlayerController* PC,
	UMapTeleportRCO* RCO,
	int32 RequestId,
	const FVector2D& NormalizedMapPos)
{
	auto Reject = [RCO, RequestId](EMapTeleportResult Reason)
	{
		if (RCO)
		{
			RCO->Client_TeleportFinished(RequestId, Reason, FVector::ZeroVector);
		}
	};

	if (!PC || !PC->HasAuthority())
	{
		return;
	}

	UWorld* World = PC->GetWorld();
	AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn());
	if (!World || !Character)
	{
		Reject(EMapTeleportResult::NotAllowedNow);
		return;
	}

	const double Now = FPlatformTime::Seconds();
	if (const double* LastTime = LastTeleportRequestTime.Find(PC))
	{
		if (Now - *LastTime < TeleportCooldownSeconds)
		{
			Reject(EMapTeleportResult::Busy);
			return;
		}
	}

	if (ActiveServerJobs.Contains(PC))
	{
		Reject(EMapTeleportResult::Busy);
		return;
	}

	if (Character->IsDrivingVehicle())
	{
		Reject(EMapTeleportResult::InVehicle);
		return;
	}

	const UFGCharacterMovementComponent* FGMove = Character->GetFGMovementComponent();
	if (!Character->IsAliveAndWell()
		|| Character->IsRagdolled()
		|| Character->IsInPortal()
		|| (FGMove && FGMove->IsInHyperPipe()))
	{
		Reject(EMapTeleportResult::NotAllowedNow);
		return;
	}

	AFGMinimapCaptureActor* Capture = UFGMapFunctionLibrary::GetMinimapCaptureActor(World);
	if (!Capture)
	{
		Reject(EMapTeleportResult::BadTarget);
		return;
	}

	const FVector OriginLoc = Character->GetActorLocation();
	bool bHeightCheckedUpfront = false;
	if (!FMapTeleportFogCheck::IsNormalizedLocationExplored(World, NormalizedMapPos, &OriginLoc, &bHeightCheckedUpfront))
	{
		Reject(EMapTeleportResult::Unexplored);
		return;
	}

	uint8 OriginalFogByte = 0;
	FMapTeleportFogCheck::SampleFogOfWarByte(World, NormalizedMapPos, OriginalFogByte, &OriginLoc);

	const FVector TargetWorldPos = UFGMapFunctionLibrary::GetWorldPosition(Capture, NormalizedMapPos);
	if (!FMapTeleportLanding::IsInsidePlayableWorldXY(TargetWorldPos.X, TargetWorldPos.Y))
	{
		Reject(EMapTeleportResult::BadTarget);
		return;
	}

	LastTeleportRequestTime.Add(PC, Now);

	const double HoldZ = FMapTeleportLanding::EstimateHoldZ(World, NormalizedMapPos);
	const FVector HoldLoc(TargetWorldPos.X, TargetWorldPos.Y, HoldZ);

	FServerTeleportJob Job;
	Job.RCO = RCO;
	Job.PC = PC;
	Job.Character = Character;
	Job.NormalizedMapPos = NormalizedMapPos;
	Job.TargetWorldXY = FVector(TargetWorldPos.X, TargetWorldPos.Y, 0.0);
	Job.HoldLocation = HoldLoc;
	Job.OriginLocation = OriginLoc;
	Job.OriginRotation = Character->GetActorRotation();
	Job.RequestId = RequestId;
	Job.StartedAt = Now;
	Job.OriginalFogByte = OriginalFogByte;
	Job.bHeightCheckedUpfront = bHeightCheckedUpfront;
	Job.bClientStreamingReady = PC->IsLocalController();

	FServerTeleportJob& StoredJob = ActiveServerJobs.Add(PC, Job);
	SuppressFogOfWarForJob(World, StoredJob);

	if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
	{
		Move->StopMovementImmediately();
		Move->SetMovementMode(MOVE_Flying);
	}

	Character->TeleportTo(HoldLoc, StoredJob.OriginRotation, false, true);

	UE_LOG(LogMapTeleport, Log, TEXT("Teleport request %d: holding player at %s (origFog=%u, upfrontHeight=%d)"),
		RequestId, *HoldLoc.ToCompactString(), OriginalFogByte, bHeightCheckedUpfront ? 1 : 0);

	if (RCO)
	{
		RCO->Client_TeleportHold(RequestId, HoldLoc);
	}
}

void UMapTeleportSubsystem::HandleServerTeleportBackRequest(
	AFGPlayerController* PC,
	UMapTeleportRCO* RCO,
	int32 RequestId)
{
	auto Reject = [RCO, RequestId](EMapTeleportResult Reason)
	{
		if (RCO)
		{
			RCO->Client_TeleportFinished(RequestId, Reason, FVector::ZeroVector);
		}
	};

	if (!PC || !PC->HasAuthority())
	{
		return;
	}

	UWorld* World = PC->GetWorld();
	AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn());
	if (!World || !Character)
	{
		Reject(EMapTeleportResult::NotAllowedNow);
		return;
	}

	const double Now = FPlatformTime::Seconds();
	if (const double* LastTime = LastTeleportRequestTime.Find(PC))
	{
		if (Now - *LastTime < TeleportCooldownSeconds)
		{
			Reject(EMapTeleportResult::Busy);
			return;
		}
	}

	if (ActiveServerJobs.Contains(PC))
	{
		Reject(EMapTeleportResult::Busy);
		return;
	}

	if (Character->IsDrivingVehicle())
	{
		Reject(EMapTeleportResult::InVehicle);
		return;
	}

	const UFGCharacterMovementComponent* FGMove = Character->GetFGMovementComponent();
	if (!Character->IsAliveAndWell()
		|| Character->IsRagdolled()
		|| Character->IsInPortal()
		|| (FGMove && FGMove->IsInHyperPipe()))
	{
		Reject(EMapTeleportResult::NotAllowedNow);
		return;
	}

	const FPreviousTeleportLocation* Prev = PreviousLocations.Find(PC);
	if (!Prev || Prev->World.Get() != World || !FMapTeleportLanding::IsInsidePlayableWorldXY(Prev->Location.X, Prev->Location.Y))
	{
		Reject(EMapTeleportResult::NoPreviousLocation);
		return;
	}

	LastTeleportRequestTime.Add(PC, Now);

	const FVector HoldLoc(
		Prev->Location.X,
		Prev->Location.Y,
		FMath::Clamp(Prev->Location.Z + 250.0, -40000.0, 280000.0));

	FServerTeleportJob Job;
	Job.RCO = RCO;
	Job.PC = PC;
	Job.Character = Character;
	Job.TargetWorldXY = FVector(Prev->Location.X, Prev->Location.Y, 0.0);
	Job.ExactTargetLocation = Prev->Location;
	Job.TargetRotation = Prev->Rotation;
	Job.HoldLocation = HoldLoc;
	Job.OriginLocation = Character->GetActorLocation();
	Job.OriginRotation = Character->GetActorRotation();
	Job.RequestId = RequestId;
	Job.StartedAt = Now;
	Job.bIsBackTeleport = true;
	Job.bHeightCheckedUpfront = true;
	Job.bClientStreamingReady = PC->IsLocalController();

	FServerTeleportJob& StoredJob = ActiveServerJobs.Add(PC, Job);
	SuppressFogOfWarForJob(World, StoredJob);

	if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
	{
		Move->StopMovementImmediately();
		Move->SetMovementMode(MOVE_Flying);
	}

	Character->TeleportTo(HoldLoc, StoredJob.OriginRotation, false, true);

	UE_LOG(LogMapTeleport, Log, TEXT("Teleport-back request %d: holding player at %s"),
		RequestId, *HoldLoc.ToCompactString());

	if (RCO)
	{
		RCO->Client_TeleportHold(RequestId, HoldLoc);
	}
}

void UMapTeleportSubsystem::HandleServerClientStreamingComplete(AFGPlayerController* PC, int32 RequestId)
{
	if (!PC)
	{
		return;
	}

	if (FServerTeleportJob* Job = ActiveServerJobs.Find(PC))
	{
		if (Job->RequestId == RequestId)
		{
			Job->bClientStreamingReady = true;
		}
	}
}

void UMapTeleportSubsystem::FinishServerJobWithRollback(FServerTeleportJob& Job, EMapTeleportResult Result)
{
	AFGCharacterPlayer* Character = Job.Character.Get();
	if (Character)
	{
		Character->TeleportTo(Job.OriginLocation, Job.OriginRotation, false, true);
		if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
		{
			Move->StopMovementImmediately();
			Move->SetMovementMode(MOVE_Walking);
		}
		Character->SetLastSafeLocation(Job.OriginLocation);
	}

	if (UMapTeleportRCO* RCO = Job.RCO.Get())
	{
		RCO->Client_TeleportFinished(Job.RequestId, Result, Job.OriginLocation);
	}
}

void UMapTeleportSubsystem::TickServerJobs(double Now)
{
	TArray<TWeakObjectPtr<AFGPlayerController>> CompletedKeys;
	TArray<FServerTeleportJob> JobsToRestoreFog;

	for (TPair<TWeakObjectPtr<AFGPlayerController>, FServerTeleportJob>& Pair : ActiveServerJobs)
	{
		FServerTeleportJob& Job = Pair.Value;
		AFGPlayerController* PC = Job.PC.Get();
		AFGCharacterPlayer* Character = Job.Character.Get();

		if (!PC || !Character || PC->GetPawn() != Character || !Character->IsAliveAndWell())
		{
			JobsToRestoreFog.Add(Job);
			CompletedKeys.Add(Pair.Key);
			continue;
		}

		if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
		{
			Move->Velocity = FVector::ZeroVector;
			if (Move->MovementMode != MOVE_Flying)
			{
				Move->SetMovementMode(MOVE_Flying);
			}
		}

		if (Job.bFogRevealSuppressed)
		{
			if (UFGActorRepresentation* Rep = Job.PlayerRepresentation.Get())
			{
				EFogOfWarRevealType CurType = EFogOfWarRevealType::FOWRT_None;
				float CurRadius = 0.0f;
				FActorRepresentationProtectedAccess::GetFogReveal(Rep, CurType, CurRadius);
				if (CurType != EFogOfWarRevealType::FOWRT_None || CurRadius > 0.0f)
				{
					FActorRepresentationProtectedAccess::SetFogReveal(Rep, EFogOfWarRevealType::FOWRT_None, 0.0f);
					if (AFGActorRepresentationManager* RepMgr = Rep->GetActorRepresentationManager())
					{
						RepMgr->UpdateRepresentation(Rep);
					}
				}
			}
		}

		const double Elapsed = Now - Job.StartedAt;
		const bool bServerStreamingReady = FPlayerControllerProtectedAccess::CallIsLevelStreamingComplete(PC);
		const bool bTimedOut = Elapsed >= ServerMaxHoldSeconds;

		if (bServerStreamingReady && Job.bClientStreamingReady)
		{
			if (Job.BothReadyAt == 0.0)
			{
				Job.BothReadyAt = Now;
			}
		}

		const bool bSettled = (Job.BothReadyAt > 0.0) && ((Now - Job.BothReadyAt) >= ServerSettleSeconds);
		if (!bSettled && !bTimedOut)
		{
			continue;
		}

		FVector StandCenter = FVector::ZeroVector;
		FVector FeetLoc = FVector::ZeroVector;
		const bool bFound = Job.bIsBackTeleport
			? FMapTeleportLanding::FindSafeLandingNearExact(
				Character->GetWorld(),
				Character,
				Job.ExactTargetLocation,
				StandCenter,
				FeetLoc)
			: FMapTeleportLanding::FindSafeLanding(
				Character->GetWorld(),
				Character,
				Job.TargetWorldXY.X,
				Job.TargetWorldXY.Y,
				StandCenter,
				FeetLoc);

		if (bFound)
		{
			// On headless dedicated servers without GPU HeightData_Test access, validate against actual terrain Z.
			if (!Job.bIsBackTeleport && !Job.bHeightCheckedUpfront && Job.OriginalFogByte < 255)
			{
				const uint8 RequiredFog = FMapTeleportFogCheck::WorldZToFogByte(FeetLoc.Z);
				if (static_cast<int32>(Job.OriginalFogByte) + 6 < static_cast<int32>(RequiredFog))
				{
					UE_LOG(LogMapTeleport, Log,
						TEXT("Teleport request %d: terrain Z=%.0f requires fog >= %u (had %u) — rolling back as unexplored"),
						Job.RequestId, FeetLoc.Z, RequiredFog, Job.OriginalFogByte);
					FinishServerJobWithRollback(Job, EMapTeleportResult::Unexplored);
					JobsToRestoreFog.Add(Job);
					CompletedKeys.Add(Pair.Key);
					continue;
				}
			}

			const double LandingYaw = Job.bIsBackTeleport ? Job.TargetRotation.Yaw : Job.OriginRotation.Yaw;
			const FRotator LandingRot(0.0, LandingYaw, 0.0);
			Character->TeleportTo(StandCenter, LandingRot, false, true);
			if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
			{
				Move->StopMovementImmediately();
				Move->SetMovementMode(MOVE_Walking);
			}
			if (Job.bIsBackTeleport)
			{
				PC->ClientSetRotation(LandingRot, true);
			}
			Character->SetLastSafeLocation(StandCenter);

			FPreviousTeleportLocation PrevLoc;
			PrevLoc.World = Character->GetWorld();
			PrevLoc.Location = Job.OriginLocation;
			PrevLoc.Rotation = Job.OriginRotation;
			PreviousLocations.Add(PC, PrevLoc);

			FPostLandingGuard Guard;
			Guard.PC = PC;
			Guard.Character = Character;
			Guard.LandedStandCenter = StandCenter;
			Guard.LandedFeet = FeetLoc;
			Guard.OriginLocation = Job.OriginLocation;
			Guard.OriginRotation = Job.OriginRotation;
			Guard.ExpiresAt = Now + PostLandingGuardSeconds;
			Guard.RescueAttempts = 0;
			PostLandingGuards.Add(Character, Guard);

			UE_LOG(LogMapTeleport, Log, TEXT("Teleport request %d: landed at %s after %.2fs%s"),
				Job.RequestId, *StandCenter.ToCompactString(), Elapsed,
				bTimedOut ? TEXT(" (timed out waiting for streaming)") : TEXT(""));

			if (UMapTeleportRCO* RCO = Job.RCO.Get())
			{
				RCO->Client_TeleportFinished(Job.RequestId, EMapTeleportResult::Ok, StandCenter);
			}
		}
		else
		{
			// If collision is still cooking after IsLevelStreamingComplete, hold briefly before giving up.
			const double FloorCheckStartZ = Job.bIsBackTeleport
				? FMath::Max(Job.ExactTargetLocation.Z + 300.0, Job.HoldLocation.Z + 100.0)
				: 300000.0;
			const bool bHasAnyFloor = FMapTeleportLanding::HasSolidFloorBelow(
				Character->GetWorld(), Character, Job.TargetWorldXY.X, Job.TargetWorldXY.Y, FloorCheckStartZ, -60000.0);
			const bool bCanWaitForPhysics = !bTimedOut
				&& !bHasAnyFloor
				&& Job.BothReadyAt > 0.0
				&& (Now - Job.BothReadyAt) < NoFloorAfterSettleTimeoutSeconds;
			if (bCanWaitForPhysics)
			{
				continue;
			}

			UE_LOG(LogMapTeleport, Warning, TEXT("Teleport request %d: no safe landing near (%.0f, %.0f), rolling back"),
				Job.RequestId, Job.TargetWorldXY.X, Job.TargetWorldXY.Y);
			FinishServerJobWithRollback(Job, EMapTeleportResult::NoSafeLanding);
		}

		JobsToRestoreFog.Add(Job);
		CompletedKeys.Add(Pair.Key);
	}

	for (const TWeakObjectPtr<AFGPlayerController>& Key : CompletedKeys)
	{
		ActiveServerJobs.Remove(Key);
	}

	for (const FServerTeleportJob& FinishedJob : JobsToRestoreFog)
	{
		RestoreFogOfWarForJob(FinishedJob);
	}
}

void UMapTeleportSubsystem::TickPostLandingGuards(double Now)
{
	TArray<TWeakObjectPtr<AFGCharacterPlayer>> ExpiredKeys;

	for (TPair<TWeakObjectPtr<AFGCharacterPlayer>, FPostLandingGuard>& Pair : PostLandingGuards)
	{
		FPostLandingGuard& Guard = Pair.Value;
		AFGCharacterPlayer* Character = Guard.Character.Get();
		if (!Character || !Character->IsAliveAndWell() || Now >= Guard.ExpiresAt)
		{
			ExpiredKeys.Add(Pair.Key);
			continue;
		}

		UWorld* World = Character->GetWorld();
		if (!World)
		{
			ExpiredKeys.Add(Pair.Key);
			continue;
		}

		const FVector CurLoc = Character->GetActorLocation();
		const double KillZ = World->GetWorldSettings()
			? static_cast<double>(World->GetWorldSettings()->KillZ)
			: -50000.0;

		const bool bNearKillZ = CurLoc.Z <= KillZ + 1000.0;
		const bool bDroppedBelowLanding = CurLoc.Z < Guard.LandedFeet.Z - FallThroughThresholdCm;

		if (!bNearKillZ && !bDroppedBelowLanding)
		{
			continue;
		}

		// Only rescue if there is no solid ground beneath the player (fell through map, not jumping onto lower ground).
		if (!bNearKillZ && FMapTeleportLanding::HasSolidFloorBelow(World, Character, CurLoc.X, CurLoc.Y, CurLoc.Z + 50.0, KillZ))
		{
			continue;
		}

		++Guard.RescueAttempts;
		FVector RescueStand = Guard.LandedStandCenter;
		FVector RescueFeet = Guard.LandedFeet;

		if (Guard.RescueAttempts > MaxWatchdogRescues
			|| !FMapTeleportLanding::FindSafeLanding(World, Character, Guard.LandedFeet.X, Guard.LandedFeet.Y, RescueStand, RescueFeet))
		{
			UE_LOG(LogMapTeleport, Warning, TEXT("Watchdog rescued player to origin after fall-through"));
			Character->TeleportTo(Guard.OriginLocation, Guard.OriginRotation, false, true);
			if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
			{
				Move->StopMovementImmediately();
				Move->SetMovementMode(MOVE_Walking);
			}
			Character->SetLastSafeLocation(Guard.OriginLocation);
			ExpiredKeys.Add(Pair.Key);
			continue;
		}

		UE_LOG(LogMapTeleport, Warning, TEXT("Watchdog detected void fall-through; re-snapped player to %s"),
			*RescueStand.ToCompactString());
		Character->TeleportTo(RescueStand, Character->GetActorRotation(), false, true);
		if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
		{
			Move->StopMovementImmediately();
			Move->SetMovementMode(MOVE_Walking);
		}
		Guard.LandedStandCenter = RescueStand;
		Guard.LandedFeet = RescueFeet;
		Guard.ExpiresAt = Now + PostLandingGuardSeconds;
	}

	for (const TWeakObjectPtr<AFGCharacterPlayer>& Key : ExpiredKeys)
	{
		PostLandingGuards.Remove(Key);
	}
}

bool UMapTeleportSubsystem::Tick(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();

	if (ActiveServerJobs.Num() > 0)
	{
		TickServerJobs(Now);
	}

	if (PostLandingGuards.Num() > 0)
	{
		TickPostLandingGuards(Now);
	}

#if !UE_SERVER
	if (!IsRunningDedicatedServer())
	{
		TickClientState(Now);
	}
#endif

	return true;
}

#if !UE_SERVER

void UMapTeleportSubsystem::InstallMapHooks()
{
	if (bMapHooksInstalled)
	{
		return;
	}
	bMapHooksInstalled = true;

	UFGMapWidget* MapCDO = GetMutableDefault<UFGMapWidget>();
	if (!MapCDO)
	{
		return;
	}

	using FMapWidgetVoidFn = void (UFGMapWidget::*)();

	FMapWidgetVoidFn NativeConstructPtr = &FMapWidgetProtectedAccess::NativeConstruct;
	FNativeHookManagerInternal::RegisterHookFunction(
		TEXT("UFGMapWidget::NativeConstruct"),
		ConvertFunctionPointer(NativeConstructPtr),
		MapCDO,
		reinterpret_cast<void*>(&Hook_MapNativeConstruct),
		reinterpret_cast<void**>(&GOriginalMapNativeConstruct));

	FMapWidgetVoidFn NativeDestructPtr = &FMapWidgetProtectedAccess::NativeDestruct;
	FNativeHookManagerInternal::RegisterHookFunction(
		TEXT("UFGMapWidget::NativeDestruct"),
		ConvertFunctionPointer(NativeDestructPtr),
		MapCDO,
		reinterpret_cast<void*>(&Hook_MapNativeDestruct),
		reinterpret_cast<void**>(&GOriginalMapNativeDestruct));
}

void UMapTeleportSubsystem::RegisterInputProcessor()
{
	if (!FSlateApplication::IsInitialized() || InputProcessor.IsValid())
	{
		return;
	}

	InputProcessor = MakeShared<FMapTeleportInputProcessor>(this);
	FSlateApplication::Get().RegisterInputPreProcessor(InputProcessor, 0);
}

void UMapTeleportSubsystem::UnregisterInputProcessor()
{
	if (InputProcessor.IsValid())
	{
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().UnregisterInputPreProcessor(InputProcessor);
		}
		InputProcessor.Reset();
	}
}

bool UMapTeleportSubsystem::IsMapOpen() const
{
	return ActiveMapWidget.IsValid();
}

void UMapTeleportSubsystem::HandleMapOpened(UFGMapWidget* MapWidget)
{
	if (!MapWidget)
	{
		return;
	}

	ActiveMapWidget = MapWidget;

	// Pre-warm the HeightData_Test cache so the first Shift+Click has instant Fog of War validation.
	uint8 WarmupHeight = 0;
	FMapTeleportFogCheck::SampleMapHeightByte(MapWidget->GetWorld(), FVector2D(0.5, 0.5), WarmupHeight);

	ShowOverlayForWorld(MapWidget->GetWorld());
	UpdateOverlayState();
}

void UMapTeleportSubsystem::HandleMapClosed(UFGMapWidget* MapWidget)
{
	if (ActiveMapWidget.Get() == MapWidget)
	{
		ActiveMapWidget.Reset();
	}
	UpdateOverlayState();
}

void UMapTeleportSubsystem::ShowOverlayForWorld(UWorld* World)
{
	if (!World || !World->GetGameViewport())
	{
		return;
	}

	if (ActiveOverlay.IsValid() && OverlayWorld.Get() == World)
	{
		return;
	}

	RemoveOverlayFromViewport();

	OverlayWorld = World;
	ActiveOverlay = SNew(SMapTeleportOverlay)
		.OnBackClicked(FSimpleDelegate::CreateUObject(this, &UMapTeleportSubsystem::RequestTeleportBack));
	World->GetGameViewport()->AddViewportWidgetContent(ActiveOverlay.ToSharedRef(), 110);
}

void UMapTeleportSubsystem::RemoveOverlayFromViewport()
{
	if (ActiveOverlay.IsValid())
	{
		if (OverlayWorld.IsValid() && OverlayWorld->GetGameViewport())
		{
			OverlayWorld->GetGameViewport()->RemoveViewportWidgetContent(ActiveOverlay.ToSharedRef());
		}
		ActiveOverlay.Reset();
	}
	OverlayWorld.Reset();
}

void UMapTeleportSubsystem::SetTransientStatus(const FText& Message, const FLinearColor& AccentColor, double DurationSeconds)
{
	TransientStatusText = Message;
	TransientStatusColor = AccentColor;
	TransientStatusExpiresAt = FPlatformTime::Seconds() + DurationSeconds;
	UpdateOverlayState();
}

void UMapTeleportSubsystem::UpdateOverlayState()
{
	const double Now = FPlatformTime::Seconds();
	const bool bHasTransient = !TransientStatusText.IsEmpty() && Now < TransientStatusExpiresAt;
	const bool bMapOpen = ActiveMapWidget.IsValid();

	if (!bMapOpen && !ClientPending.bActive && !bHasTransient)
	{
		RemoveOverlayFromViewport();
		return;
	}

	if (!ActiveOverlay.IsValid())
	{
		UWorld* World = ActiveMapWidget.IsValid() ? ActiveMapWidget->GetWorld() : GetWorld();
		ShowOverlayForWorld(World);
	}

	if (!ActiveOverlay.IsValid())
	{
		return;
	}

	UWorld* CurrentWorld = ActiveMapWidget.IsValid() ? ActiveMapWidget->GetWorld() : OverlayWorld.Get();
	if (bHasPreviousLocation && PreviousLocationWorld.Get() != CurrentWorld)
	{
		bHasPreviousLocation = false;
		PreviousLocationWorld.Reset();
	}

	UpdateOverlayPlacement();
	ActiveOverlay->SetBackButtonVisible(bMapOpen && !ClientPending.bActive && bHasPreviousLocation);

	if (ClientPending.bActive)
	{
		ActiveOverlay->SetBannerState(
			FText::FromString(TEXT("Teleporting — loading terrain...")),
			ColorStatusInfo,
			true);
		return;
	}

	if (bHasTransient)
	{
		ActiveOverlay->SetBannerState(TransientStatusText, TransientStatusColor, true);
		return;
	}

	if (bMapOpen)
	{
		ActiveOverlay->SetBannerState(
			FText::FromString(TEXT("Shift + Click map to teleport")),
			ColorHintOrange,
			true);
		return;
	}

	ActiveOverlay->SetBannerState(FText::GetEmpty(), ColorHintOrange, false);
}

void UMapTeleportSubsystem::UpdateOverlayPlacement()
{
	if (!ActiveOverlay.IsValid())
	{
		return;
	}

	UFGMapWidget* MapWidget = ActiveMapWidget.Get();
	if (!MapWidget)
	{
		ActiveOverlay->ResetToTopCenterPlacement();
		return;
	}

	const FGeometry& OverlayGeom = ActiveOverlay->GetCachedGeometry();
	const FVector2D OverlaySize = OverlayGeom.GetLocalSize();
	if (OverlaySize.X < 64.0 || OverlaySize.Y < 64.0)
	{
		return;
	}

	// Walk up through parent panels and enclosing UUserWidgets (Widget_Window_DarkMode / Widget_MapContainer).
	UWidget* TopOwnerWidget = MapWidget;
	UWidget* Cursor = MapWidget;
	for (int32 Step = 0; Step < 24 && Cursor; ++Step)
	{
		TopOwnerWidget = Cursor;
		if (UPanelWidget* ParentPanel = Cursor->GetParent())
		{
			Cursor = ParentPanel;
			continue;
		}
		if (UWidgetTree* Tree = Cast<UWidgetTree>(Cursor->GetOuter()))
		{
			if (UUserWidget* OwningUserWidget = Cast<UUserWidget>(Tree->GetOuter()))
			{
				Cursor = OwningUserWidget;
				continue;
			}
		}
		break;
	}

	TSet<UWidget*> Visited;
	TArray<UWidget*> AllWidgets;
	CollectWidgetsRecursive(TopOwnerWidget, Visited, AllWidgets);

	UWidget* FooterWidget = nullptr;
	UWidget* WindowWidget = nullptr;

	for (UWidget* Widget : AllWidgets)
	{
		if (!Widget || !IsWidgetVisibleOnScreen(Widget))
		{
			continue;
		}

		const FString Name = Widget->GetName();
		const FGeometry& Geom = Widget->GetCachedGeometry();
		const FVector2D AbsSize = Geom.GetAbsoluteSize();

		if (Name.Contains(TEXT("MarkerPicker")))
		{
			if (AbsSize.X >= 300.0 && AbsSize.Y >= 24.0 && AbsSize.Y <= 220.0)
			{
				FooterWidget = Widget;
				break;
			}
		}

		if (!WindowWidget && Name.Contains(TEXT("Widget_Window_DarkMode")) && AbsSize.X >= 400.0 && AbsSize.Y >= 300.0)
		{
			WindowWidget = Widget;
		}
	}

	if (FooterWidget)
	{
		const FGeometry& FooterGeom = FooterWidget->GetCachedGeometry();
		const FVector2D AbsTopLeft = FooterGeom.GetAbsolutePositionAtCoordinates(FVector2D(0.0, 0.0));
		const FVector2D AbsBottomRight = FooterGeom.GetAbsolutePositionAtCoordinates(FVector2D(1.0, 1.0));
		const FVector2D LocalTopLeft = OverlayGeom.AbsoluteToLocal(AbsTopLeft);
		const FVector2D LocalBottomRight = OverlayGeom.AbsoluteToLocal(AbsBottomRight);
		const float FooterWidth = static_cast<float>(LocalBottomRight.X - LocalTopLeft.X);
		const float FooterHeight = static_cast<float>(LocalBottomRight.Y - LocalTopLeft.Y);
		if (FooterHeight >= 24.0f && FooterHeight <= 220.0f && FooterWidth >= 300.0f)
		{
			const float LeftMargin = FMath::Max(16.0f, FooterWidth * 0.014f);
			const float MaxWidth = bHasPreviousLocation
				? FMath::Clamp(FooterWidth * 0.24f, 220.0f, 400.0f)
				: FMath::Clamp(FooterWidth * 0.19f, 180.0f, 320.0f);
			ActiveOverlay->SetFooterPlacement(
				static_cast<float>(LocalTopLeft.X) + LeftMargin,
				static_cast<float>(LocalTopLeft.Y),
				FooterHeight,
				MaxWidth);
			return;
		}
	}

	// Fallback: place in the bottom-left footer band between UFGMapWidget's bottom and the window's bottom.
	if (WindowWidget)
	{
		const FGeometry& WinGeom = WindowWidget->GetCachedGeometry();
		const FGeometry& MapGeom = MapWidget->GetCachedGeometry();
		const FVector2D AbsMapBottomLeft = MapGeom.GetAbsolutePositionAtCoordinates(FVector2D(0.0, 1.0));
		const FVector2D AbsWinBottomRight = WinGeom.GetAbsolutePositionAtCoordinates(FVector2D(1.0, 1.0));
		const FVector2D LocalTopLeft = OverlayGeom.AbsoluteToLocal(AbsMapBottomLeft);
		const FVector2D LocalBottomRight = OverlayGeom.AbsoluteToLocal(AbsWinBottomRight);
		const float FooterWidth = static_cast<float>(LocalBottomRight.X - LocalTopLeft.X);
		const float FooterHeight = static_cast<float>(LocalBottomRight.Y - LocalTopLeft.Y);
		if (FooterHeight >= 24.0f && FooterHeight <= 220.0f && FooterWidth >= 300.0f)
		{
			const float LeftMargin = FMath::Max(16.0f, FooterWidth * 0.014f);
			const float MaxWidth = bHasPreviousLocation
				? FMath::Clamp(FooterWidth * 0.24f, 220.0f, 400.0f)
				: FMath::Clamp(FooterWidth * 0.19f, 180.0f, 320.0f);
			ActiveOverlay->SetFooterPlacement(
				static_cast<float>(LocalTopLeft.X) + LeftMargin,
				static_cast<float>(LocalTopLeft.Y),
				FooterHeight,
				MaxWidth);
			return;
		}
	}

	// Final fallback proportional to viewport size (matches bottom-left footer slot).
	const float FallbackMaxWidth = bHasPreviousLocation
		? FMath::Clamp(static_cast<float>(OverlaySize.X * 0.24), 220.0f, 400.0f)
		: FMath::Clamp(static_cast<float>(OverlaySize.X * 0.19), 180.0f, 320.0f);
	ActiveOverlay->SetFooterPlacement(
		static_cast<float>(OverlaySize.X * 0.023),
		static_cast<float>(OverlaySize.Y * 0.840),
		static_cast<float>(OverlaySize.Y * 0.075),
		FallbackMaxWidth);
}

bool UMapTeleportSubsystem::TryHandleMapClick(const FVector2D& ScreenSpacePos)
{
	UFGMapWidget* MapWidget = ActiveMapWidget.Get();
	if (!MapWidget)
	{
		return false;
	}

	UWorld* World = MapWidget->GetWorld();
	if (!World)
	{
		return false;
	}

	if (IsClickBlockedByUiMenu(MapWidget, ScreenSpacePos))
	{
		return false;
	}

	UWidget* MapSurface = ResolveMapSurfaceWidget(MapWidget, World);
	if (!MapSurface)
	{
		UE_LOG(LogMapTeleport, Warning, TEXT("Could not locate map surface widget inside UFGMapWidget"));
		return false;
	}

	// Ensure click lies within the visible map viewport bounds.
	if (!MapWidget->GetCachedGeometry().IsUnderLocation(ScreenSpacePos))
	{
		return false;
	}

	const FGeometry& SurfaceGeom = MapSurface->GetCachedGeometry();
	const FVector2D LocalSize = SurfaceGeom.GetLocalSize();
	if (LocalSize.X <= 1.0 || LocalSize.Y <= 1.0)
	{
		return false;
	}

	const FVector2D LocalPos = SurfaceGeom.AbsoluteToLocal(ScreenSpacePos);
	const FVector2D NormalizedPos(LocalPos.X / LocalSize.X, LocalPos.Y / LocalSize.Y);
	if (NormalizedPos.X < 0.0 || NormalizedPos.X > 1.0 || NormalizedPos.Y < 0.0 || NormalizedPos.Y > 1.0)
	{
		return false;
	}

	RequestMapTeleport(World, NormalizedPos);
	return true;
}

void UMapTeleportSubsystem::RequestMapTeleport(UWorld* World, const FVector2D& NormalizedMapPos)
{
	if (!World)
	{
		return;
	}

	if (ClientPending.bActive)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::Busy), ColorStatusWarn, 2.5);
		return;
	}

	AFGPlayerController* PC = Cast<AFGPlayerController>(World->GetFirstPlayerController());
	AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
	if (!PC || !Character)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::NotAllowedNow), ColorStatusWarn, 2.5);
		return;
	}

	if (Character->IsDrivingVehicle())
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::InVehicle), ColorStatusWarn, 3.0);
		return;
	}

	const FVector PlayerLoc = Character->GetActorLocation();
	if (!FMapTeleportFogCheck::IsNormalizedLocationExplored(World, NormalizedMapPos, &PlayerLoc))
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::Unexplored), ColorStatusWarn, 2.5);
		return;
	}

	UMapTeleportRCO* RCO = PC->GetRemoteCallObjectOfClass<UMapTeleportRCO>();
	if (!RCO)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::ServerMissingMod), ColorStatusError, 4.0);
		return;
	}

	const int32 RequestId = ++NextClientRequestId;
	ClientPending = FClientPendingTeleport();
	ClientPending.RequestId = RequestId;
	ClientPending.SentAt = FPlatformTime::Seconds();
	ClientPending.bActive = true;

	UpdateOverlayState();
	RCO->Server_RequestMapTeleport(RequestId, NormalizedMapPos);
}

void UMapTeleportSubsystem::RequestTeleportBack()
{
	UWorld* World = ActiveMapWidget.IsValid() ? ActiveMapWidget->GetWorld() : (OverlayWorld.IsValid() ? OverlayWorld.Get() : GetWorld());
	if (!World)
	{
		return;
	}

	if (ClientPending.bActive)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::Busy), ColorStatusWarn, 2.5);
		return;
	}

	if (!bHasPreviousLocation || PreviousLocationWorld.Get() != World)
	{
		bHasPreviousLocation = false;
		PreviousLocationWorld.Reset();
		SetTransientStatus(ResultToMessage(EMapTeleportResult::NoPreviousLocation), ColorStatusWarn, 2.5);
		return;
	}

	AFGPlayerController* PC = Cast<AFGPlayerController>(World->GetFirstPlayerController());
	AFGCharacterPlayer* Character = PC ? Cast<AFGCharacterPlayer>(PC->GetPawn()) : nullptr;
	if (!PC || !Character)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::NotAllowedNow), ColorStatusWarn, 2.5);
		return;
	}

	if (Character->IsDrivingVehicle())
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::InVehicle), ColorStatusWarn, 3.0);
		return;
	}

	UMapTeleportRCO* RCO = PC->GetRemoteCallObjectOfClass<UMapTeleportRCO>();
	if (!RCO)
	{
		SetTransientStatus(ResultToMessage(EMapTeleportResult::ServerMissingMod), ColorStatusError, 4.0);
		return;
	}

	const int32 RequestId = ++NextClientRequestId;
	ClientPending = FClientPendingTeleport();
	ClientPending.RequestId = RequestId;
	ClientPending.SentAt = FPlatformTime::Seconds();
	ClientPending.bActive = true;

	UpdateOverlayState();
	RCO->Server_RequestTeleportBack(RequestId);
}

void UMapTeleportSubsystem::HandleClientTeleportHold(int32 RequestId, const FVector& HoldLocation)
{
	if (!ClientPending.bActive || ClientPending.RequestId != RequestId)
	{
		return;
	}

	ClientPending.bHolding = true;
	ClientPending.HoldLocation = HoldLocation;
	ClientPending.HoldStartedAt = FPlatformTime::Seconds();

	UWorld* World = OverlayWorld.IsValid() ? OverlayWorld.Get() : GetWorld();
	AFGPlayerController* PC = World ? Cast<AFGPlayerController>(World->GetFirstPlayerController()) : nullptr;
	if (PC)
	{
		if (ActiveMapWidget.IsValid())
		{
			FPlayerControllerProtectedAccess::CallToggleMap(PC);
		}

		if (!ClientPending.bMoveInputIgnored)
		{
			PC->SetIgnoreMoveInput(true);
			ClientPending.bMoveInputIgnored = true;
		}

		if (AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn()))
		{
			if (!Character->HasAuthority())
			{
				if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
				{
					Move->StopMovementImmediately();
					Move->SetMovementMode(MOVE_Flying);
				}
			}
		}
	}

	UpdateOverlayState();
}

void UMapTeleportSubsystem::HandleClientTeleportFinished(
	int32 RequestId,
	EMapTeleportResult Result,
	const FVector& FinalLocation)
{
	if (!ClientPending.bActive || ClientPending.RequestId != RequestId)
	{
		return;
	}

	UWorld* World = OverlayWorld.IsValid() ? OverlayWorld.Get() : GetWorld();
	AFGPlayerController* PC = World ? Cast<AFGPlayerController>(World->GetFirstPlayerController()) : nullptr;
	RestoreClientInputState(PC);

	if (PC)
	{
		if (AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn()))
		{
			if (!Character->HasAuthority())
			{
				if (UCharacterMovementComponent* Move = Character->GetCharacterMovement())
				{
					Move->StopMovementImmediately();
					Move->SetMovementMode(MOVE_Walking);
				}
			}
		}
	}

	ClientPending = FClientPendingTeleport();

	if (Result != EMapTeleportResult::Ok)
	{
		if (Result == EMapTeleportResult::NoPreviousLocation)
		{
			bHasPreviousLocation = false;
			PreviousLocationWorld.Reset();
		}
		const FLinearColor Color = (Result == EMapTeleportResult::NoSafeLanding || Result == EMapTeleportResult::ServerMissingMod)
			? ColorStatusError
			: ColorStatusWarn;
		SetTransientStatus(ResultToMessage(Result), Color, 3.5);
	}
	else
	{
		bHasPreviousLocation = true;
		PreviousLocationWorld = World;
		TransientStatusText = FText::GetEmpty();
		TransientStatusExpiresAt = 0.0;
		UpdateOverlayState();
	}
}

void UMapTeleportSubsystem::RestoreClientInputState(AFGPlayerController* PC)
{
	if (ClientPending.bMoveInputIgnored)
	{
		if (PC)
		{
			PC->SetIgnoreMoveInput(false);
		}
		ClientPending.bMoveInputIgnored = false;
	}
}

void UMapTeleportSubsystem::TickClientState(double Now)
{
	if (ActiveMapWidget.IsValid() && ActiveOverlay.IsValid())
	{
		UpdateOverlayPlacement();
	}

	if (ClientPending.bActive)
	{
		UWorld* World = OverlayWorld.IsValid() ? OverlayWorld.Get() : GetWorld();
		AFGPlayerController* PC = World ? Cast<AFGPlayerController>(World->GetFirstPlayerController()) : nullptr;

		if (Now - ClientPending.SentAt > ClientRequestTimeoutSeconds)
		{
			RestoreClientInputState(PC);
			ClientPending = FClientPendingTeleport();
			SetTransientStatus(
				FText::FromString(TEXT("Teleport timed out waiting for server")),
				ColorStatusError,
				3.5);
			return;
		}

		// Remote multiplayer client: confirm both World Partition streaming AND local Chaos floor collision.
		if (ClientPending.bHolding && !ClientPending.bStreamingNotified && PC && !PC->HasAuthority())
		{
			if (FPlayerControllerProtectedAccess::CallIsLevelStreamingComplete(PC))
			{
				if (ClientPending.StreamReadyAt == 0.0)
				{
					ClientPending.StreamReadyAt = Now;
				}

				const AFGCharacterPlayer* Character = Cast<AFGCharacterPlayer>(PC->GetPawn());
				const bool bLocalFloorReady = Character && (
					FMapTeleportLanding::HasSolidFloorBelow(
						World,
						Character,
						ClientPending.HoldLocation.X,
						ClientPending.HoldLocation.Y,
						ClientPending.HoldLocation.Z + 200.0,
						-60000.0)
					|| FMapTeleportLanding::HasSolidFloorBelow(
						World,
						Character,
						ClientPending.HoldLocation.X,
						ClientPending.HoldLocation.Y,
						300000.0,
						-60000.0));

				const bool bGraceElapsed = (Now - ClientPending.StreamReadyAt) >= ClientFloorCheckGraceSeconds;
				if (bLocalFloorReady || bGraceElapsed)
				{
					if (UMapTeleportRCO* RCO = PC->GetRemoteCallObjectOfClass<UMapTeleportRCO>())
					{
						RCO->Server_NotifyStreamingComplete(ClientPending.RequestId);
					}
					ClientPending.bStreamingNotified = true;
				}
			}
		}
	}

	if (!TransientStatusText.IsEmpty() && Now >= TransientStatusExpiresAt)
	{
		TransientStatusText = FText::GetEmpty();
		TransientStatusExpiresAt = 0.0;
		UpdateOverlayState();
	}
}

#endif
