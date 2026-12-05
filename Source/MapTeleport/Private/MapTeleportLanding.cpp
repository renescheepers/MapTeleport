#include "MapTeleportLanding.h"

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FGMapCompassSettings.h"
#include "FGWorldHeightData.h"
#include "GameFramework/Character.h"
#include "GameFramework/PhysicsVolume.h"
#include "GameFramework/WorldSettings.h"
#include "MapTeleportFogCheck.h"

namespace
{
	constexpr double SkyTraceStartZ = 300000.0;
	constexpr double SkyTraceEndZ = -60000.0;
	constexpr float MinWalkableNormalZ = 0.70f;
	constexpr double HoldHeightOffsetCm = 2500.0;
	constexpr double DefaultHoldZ = 50000.0;
	constexpr double MinSafeHoldZ = -40000.0;
	constexpr double MaxSafeHoldZ = 280000.0;

	FCollisionQueryParams MakeQueryParams(const AActor* IgnoreActor)
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(MapTeleportLanding), false, IgnoreActor);
		Params.bReturnPhysicalMaterial = false;
		return Params;
	}

	double GetKillZ(UWorld* World)
	{
		if (World)
		{
			if (const AWorldSettings* Settings = World->GetWorldSettings())
			{
				return static_cast<double>(Settings->KillZ);
			}
		}
		return -50000.0;
	}

	bool IsDeepWater(const TArray<const APhysicsVolume*, TInlineAllocator<32>>& WaterVolumes, const FVector& Feet)
	{
		const FVector ChestPoint = Feet + FVector(0.0, 0.0, 120.0);
		for (const APhysicsVolume* Volume : WaterVolumes)
		{
			if (Volume && Volume->EncompassesPoint(ChestPoint))
			{
				return true;
			}
		}
		return false;
	}

	bool EvaluateCandidate(
		UWorld* World,
		const ACharacter* Character,
		const UCapsuleComponent* Capsule,
		const TArray<const APhysicsVolume*, TInlineAllocator<32>>& WaterVolumes,
		double KillZ,
		double X,
		double Y,
		double TraceFromZ,
		double TraceToZ,
		FVector& OutStandCenter,
		FVector& OutFeet)
	{
		const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
		const FCollisionResponseParams Resp(Capsule->GetCollisionResponseToChannels());
		const FCollisionQueryParams Params = MakeQueryParams(Character);

		FHitResult Hit;
		if (!World->LineTraceSingleByChannel(
			Hit,
			FVector(X, Y, TraceFromZ),
			FVector(X, Y, TraceToZ),
			Channel,
			Params,
			Resp))
		{
			return false;
		}

		if (Hit.bStartPenetrating || Hit.ImpactNormal.Z < MinWalkableNormalZ)
		{
			return false;
		}

		if (Hit.ImpactPoint.Z <= KillZ + 500.0)
		{
			return false;
		}

		if (IsDeepWater(WaterVolumes, Hit.ImpactPoint))
		{
			return false;
		}

		const float Radius = Capsule->GetScaledCapsuleRadius();
		const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
		const FVector StandCenter = Hit.ImpactPoint + FVector(0.0, 0.0, HalfHeight + 6.0);
		const FCollisionShape CapsuleShape = FCollisionShape::MakeCapsule(
			FMath::Max(Radius - 1.0f, 10.0f),
			FMath::Max(HalfHeight - 1.0f, 20.0f));

		if (World->OverlapBlockingTestByChannel(StandCenter, FQuat::Identity, Channel, CapsuleShape, Params, Resp))
		{
			return false;
		}

		// Verify vertical clearance immediately above the capsule so nothing clips into the player's head.
		if (World->SweepTestByChannel(
			StandCenter + FVector(0.0, 0.0, 60.0),
			StandCenter,
			FQuat::Identity,
			Channel,
			CapsuleShape,
			Params,
			Resp))
		{
			return false;
		}

		OutStandCenter = StandCenter;
		OutFeet = Hit.ImpactPoint;
		return true;
	}
}

bool FMapTeleportLanding::IsInsidePlayableWorldXY(double X, double Y)
{
	return !FMath::IsNaN(X) && !FMath::IsNaN(Y)
		&& X > -400000.0 && X < 500000.0
		&& Y > -420000.0 && Y < 400000.0;
}

double FMapTeleportLanding::EstimateHoldZ(UWorld* World, const FVector2D& NormalizedPos)
{
	double GroundZ = 0.0;
	if (FMapTeleportFogCheck::EstimateGroundZ(World, NormalizedPos, GroundZ))
	{
		if (FMath::IsFinite(GroundZ) && GroundZ > -50000.0 && GroundZ < 260000.0)
		{
			return FMath::Clamp(GroundZ + HoldHeightOffsetCm, MinSafeHoldZ, MaxSafeHoldZ);
		}
	}

	return DefaultHoldZ;
}

bool FMapTeleportLanding::HasSolidFloorBelow(UWorld* World, const ACharacter* Character, double X, double Y, double FromZ, double ToZ)
{
	if (!World || !Character)
	{
		return false;
	}

	const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
	if (!Capsule)
	{
		return false;
	}

	FHitResult Hit;
	const FCollisionResponseParams Resp(Capsule->GetCollisionResponseToChannels());
	if (!World->LineTraceSingleByChannel(
		Hit,
		FVector(X, Y, FromZ),
		FVector(X, Y, ToZ),
		Capsule->GetCollisionObjectType(),
		MakeQueryParams(Character),
		Resp))
	{
		return false;
	}

	return !Hit.bStartPenetrating;
}

bool FMapTeleportLanding::FindSafeLanding(
	UWorld* World,
	const ACharacter* Character,
	double TargetX,
	double TargetY,
	FVector& OutStandCenter,
	FVector& OutFeetLocation)
{
	if (!World || !Character)
	{
		return false;
	}

	const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
	if (!Capsule)
	{
		return false;
	}

	TArray<const APhysicsVolume*, TInlineAllocator<32>> WaterVolumes;
	for (TActorIterator<APhysicsVolume> It(World); It; ++It)
	{
		if (It->bWaterVolume)
		{
			WaterVolumes.Add(*It);
		}
	}

	const double KillZ = GetKillZ(World);
	static constexpr double RadiiCm[] = { 0.0, 200.0, 400.0, 700.0, 1000.0, 1500.0, 2000.0, 3000.0 };

	for (const double Radius : RadiiCm)
	{
		const int32 Steps = (Radius <= 0.0) ? 1 : FMath::Max(12, FMath::CeilToInt(2.0 * PI * Radius / 250.0));
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			const double Angle = (2.0 * PI * Step) / Steps;
			const double CandidateX = TargetX + Radius * FMath::Cos(Angle);
			const double CandidateY = TargetY + Radius * FMath::Sin(Angle);

			if (EvaluateCandidate(World, Character, Capsule, WaterVolumes, KillZ, CandidateX, CandidateY, SkyTraceStartZ, SkyTraceEndZ, OutStandCenter, OutFeetLocation))
			{
				return true;
			}
		}
	}

	return false;
}

bool FMapTeleportLanding::FindSafeLandingNearExact(
	UWorld* World,
	const ACharacter* Character,
	const FVector& TargetLocation,
	FVector& OutStandCenter,
	FVector& OutFeetLocation)
{
	if (!World || !Character)
	{
		return false;
	}

	const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
	if (!Capsule)
	{
		return false;
	}

	TArray<const APhysicsVolume*, TInlineAllocator<32>> WaterVolumes;
	for (TActorIterator<APhysicsVolume> It(World); It; ++It)
	{
		if (It->bWaterVolume)
		{
			WaterVolumes.Add(*It);
		}
	}

	const double KillZ = GetKillZ(World);

	// Try the exact previous floor first so caves and interior factory levels return to the same elevation.
	if (EvaluateCandidate(
		World, Character, Capsule, WaterVolumes, KillZ,
		TargetLocation.X, TargetLocation.Y,
		TargetLocation.Z + 80.0, TargetLocation.Z - 400.0,
		OutStandCenter, OutFeetLocation))
	{
		return true;
	}

	static constexpr double NearRadiiCm[] = { 200.0, 400.0, 700.0, 1000.0, 1500.0 };
	for (const double Radius : NearRadiiCm)
	{
		const int32 Steps = FMath::Max(12, FMath::CeilToInt(2.0 * PI * Radius / 250.0));
		for (int32 Step = 0; Step < Steps; ++Step)
		{
			const double Angle = (2.0 * PI * Step) / Steps;
			const double CandidateX = TargetLocation.X + Radius * FMath::Cos(Angle);
			const double CandidateY = TargetLocation.Y + Radius * FMath::Sin(Angle);

			if (EvaluateCandidate(
				World, Character, Capsule, WaterVolumes, KillZ,
				CandidateX, CandidateY,
				TargetLocation.Z + 250.0, TargetLocation.Z - 800.0,
				OutStandCenter, OutFeetLocation))
			{
				return true;
			}
		}
	}

	return FindSafeLanding(World, Character, TargetLocation.X, TargetLocation.Y, OutStandCenter, OutFeetLocation);
}
